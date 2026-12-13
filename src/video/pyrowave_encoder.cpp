#include "video/pyrowave_encoder.hpp"
#include "video/ffmpeg_encoder.hpp"
#include <algorithm>
#include <climits>
#include <cstring>

#ifdef ASL_HAS_PYROWAVE
#include <vulkan/vulkan.h>
#include "pyrowave.h"
#endif

extern "C" {
#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace asl {
namespace {
constexpr int kMaxPyrowaveBitrateKbps = 500000;
constexpr size_t kMinFrameBytes = 4096;
// Keep one frame within 246 x 1420-byte type=12 packets so uint8_t indices never wrap.
constexpr size_t kMaxFrameBytes = 345000;
// Space for BitstreamSequenceHeader + alignment slack above maximum_bitstream_size.
constexpr size_t kHeaderSlackBytes = 4096;
} // namespace

bool PyrowaveEncoder::is_available(const EncoderOptions& options) {
#ifdef ASL_HAS_PYROWAVE
    if (!options.hardware || options.hdr10)
        return false;
    auto probe = [](pyrowave_chroma_subsampling chroma) {
        pyrowave_device dev = nullptr;
        if (pyrowave_create_default_device(&dev) != PYROWAVE_SUCCESS || !dev)
            return false;
        pyrowave_encoder_create_info info{};
        info.device = dev;
        info.width = 640;
        info.height = 360;
        info.chroma = chroma;
        pyrowave_encoder enc = nullptr;
        const bool ok = pyrowave_encoder_create(&info, &enc) == PYROWAVE_SUCCESS && enc != nullptr;
        if (enc)
            pyrowave_encoder_destroy(enc);
        pyrowave_device_destroy(dev);
        return ok;
    };
    static const bool vulkan_420 = probe(PYROWAVE_CHROMA_SUBSAMPLING_420);
    static const bool vulkan_444 = probe(PYROWAVE_CHROMA_SUBSAMPLING_444);
    return options.yuv444 ? vulkan_444 : vulkan_420;
#else
    (void)options;
    return false;
#endif
}

size_t PyrowaveEncoder::compute_frame_budget(int bitrate_kbps) const {
    const int64_t bytes = (int64_t(bitrate_kbps) * 1000LL * fps_.den) / (8LL * fps_.num);
    size_t clamped = static_cast<size_t>(std::clamp<int64_t>(bytes, kMinFrameBytes, kMaxFrameBytes));
    return (clamped + 15u) & ~size_t(15u);
}

bool PyrowaveEncoder::init(CodecPref codec, int w, int h, FrameRate fps, int bitrate_kbps,
                           EncodeQuality /*q*/, LatencyMode /*lat*/, const EncoderOptions& options) {
    shutdown();
#ifndef ASL_HAS_PYROWAVE
    (void)codec; (void)w; (void)h; (void)fps; (void)bitrate_kbps; (void)options;
    return false;
#else
    if (codec != CodecPref::Pyrowave || !options.hardware || options.hdr10)
        return false;
    if (w < 320 || w > 7680 || h < 240 || h > 4320 || (w & 1) || (h & 1) || fps.den <= 0 ||
        fps.num < fps.den || fps.num > 120LL * fps.den || bitrate_kbps <= 0 || bitrate_kbps > kMaxPyrowaveBitrateKbps)
        return false;

    if (pyrowave_create_default_device(&device_) != PYROWAVE_SUCCESS || !device_) {
        shutdown();
        return false;
    }
    yuv444_ = options.yuv444;
    pyrowave_encoder_create_info info{};
    info.device = device_;
    info.width = w;
    info.height = h;
    info.chroma = yuv444_ ? PYROWAVE_CHROMA_SUBSAMPLING_444 : PYROWAVE_CHROMA_SUBSAMPLING_420;
    if (pyrowave_encoder_create(&info, &encoder_) != PYROWAVE_SUCCESS || !encoder_) {
        shutdown();
        return false;
    }

    w_ = w;
    h_ = h;
    fps_ = fps;
    frame_bytes_ = compute_frame_budget(bitrate_kbps);
    const size_t chroma_w = yuv444_ ? size_t(w_) : size_t(w_ / 2);
    const size_t chroma_h = yuv444_ ? size_t(h_) : size_t(h_ / 2);
    y_plane_.assign(size_t(w_) * h_, 0);
    u_plane_.assign(chroma_w * chroma_h, 128);
    v_plane_.assign(chroma_w * chroma_h, 128);
    bitstream_.resize(frame_bytes_ + kHeaderSlackBytes);
    name_ = "pyrowave_vulkan";
    return true;
#endif
}

bool PyrowaveEncoder::set_bitrate(int kbps) {
#ifndef ASL_HAS_PYROWAVE
    (void)kbps;
    return false;
#else
    if (!encoder_ || kbps <= 0 || kbps > kMaxPyrowaveBitrateKbps)
        return false;
    frame_bytes_ = compute_frame_budget(kbps);
    if (bitstream_.size() < frame_bytes_ + kHeaderSlackBytes)
        bitstream_.resize(frame_bytes_ + kHeaderSlackBytes);
    return true;
#endif
}

bool PyrowaveEncoder::encode(const CapturedFrame& in, EncodedPacket& out) {
#ifndef ASL_HAS_PYROWAVE
    (void)in; (void)out;
    return false;
#else
    if (!encoder_ || in.format != CaptureFormat::Rgba8 || in.rgba.empty() || in.width <= 0 || in.height <= 0)
        return false;
    if (in.width > INT32_MAX / 4 || in.rgba.size() < size_t(in.width) * in.height * 4)
        return false;

    const AVPixelFormat dst_fmt = yuv444_ ? AV_PIX_FMT_YUV444P : AV_PIX_FMT_YUV420P;
    auto view = Viewport::fit(in.width, in.height, w_, h_);
    if (!sws_ || sws_w_ != in.width || sws_h_ != in.height) {
        if (sws_)
            sws_freeContext(sws_);
        sws_ = sws_getContext(in.width, in.height, AV_PIX_FMT_RGBA, view.width, view.height, dst_fmt,
                              SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_)
            return false;
        const int* bt709 = sws_getCoefficients(SWS_CS_ITU709);
        sws_setColorspaceDetails(sws_, bt709, 1, bt709, 1, 0, 1 << 16, 1 << 16);
        sws_w_ = in.width;
        sws_h_ = in.height;
    }

    const int y_stride = w_;
    const int uv_stride = yuv444_ ? w_ : (w_ / 2);
    const int chroma_shift = yuv444_ ? 0 : 1;
    uint8_t* dst[4] = {y_plane_.data(), u_plane_.data(), v_plane_.data(), nullptr};
    int dst_stride[4] = {y_stride, uv_stride, uv_stride, 0};
    if (view.width != w_ || view.height != h_) {
        std::fill(y_plane_.begin(), y_plane_.end(), uint8_t(0));
        std::fill(u_plane_.begin(), u_plane_.end(), uint8_t(128));
        std::fill(v_plane_.begin(), v_plane_.end(), uint8_t(128));
        dst[0] += size_t(view.y) * y_stride + view.x;
        dst[1] += size_t(view.y >> chroma_shift) * uv_stride + (view.x >> chroma_shift);
        dst[2] += size_t(view.y >> chroma_shift) * uv_stride + (view.x >> chroma_shift);
    }
    const uint8_t* src_slices[1] = {in.rgba.data()};
    int src_stride[1] = {in.width * 4};
    if (sws_scale(sws_, src_slices, src_stride, 0, in.height, dst, dst_stride) != view.height)
        return false;

    pyrowave_cpu_buffer cpu{};
    cpu.format = yuv444_ ? PYROWAVE_CPU_BUFFER_FORMAT_YUV444P : PYROWAVE_CPU_BUFFER_FORMAT_YUV420P;
    cpu.width = w_;
    cpu.height = h_;
    cpu.data[0] = y_plane_.data();
    cpu.data[1] = u_plane_.data();
    cpu.data[2] = v_plane_.data();
    cpu.row_stride_in_bytes[0] = size_t(y_stride);
    cpu.row_stride_in_bytes[1] = size_t(uv_stride);
    cpu.row_stride_in_bytes[2] = size_t(uv_stride);
    cpu.plane_size_in_bytes[0] = y_plane_.size();
    cpu.plane_size_in_bytes[1] = u_plane_.size();
    cpu.plane_size_in_bytes[2] = v_plane_.size();

    const pyrowave_rate_control rc{frame_bytes_};
    if (pyrowave_encoder_encode_cpu(encoder_, &cpu, &rc) != PYROWAVE_SUCCESS)
        return false;

    constexpr size_t kPacketBoundary = 1420;
    constexpr size_t kHeaderPadding = 24;
    size_t num_packets = 0;
    if (pyrowave_encoder_compute_num_packets_with_padding(encoder_, kPacketBoundary, kHeaderPadding, &num_packets) !=
            PYROWAVE_SUCCESS ||
        num_packets == 0)
        return false;

    size_t critical_packets = 1;
    if (pyrowave_encoder_compute_num_critical_packets(encoder_, 3, kPacketBoundary, kHeaderPadding,
                                                      &critical_packets) != PYROWAVE_SUCCESS ||
        critical_packets == 0)
        critical_packets = 1;

    std::vector<pyrowave_packet> packets(num_packets);
    size_t out_packets = num_packets;
    if (pyrowave_encoder_packetize_with_padding(encoder_, packets.data(), kPacketBoundary, kHeaderPadding, &out_packets,
                                                bitstream_.data(), bitstream_.size()) != PYROWAVE_SUCCESS ||
        out_packets == 0)
        return false;

    const auto& last = packets[out_packets - 1];
    const size_t total_size = last.offset + last.size;
    if (total_size == 0 || total_size > bitstream_.size())
        return false;

    out.viewport = view;
    out.pts_us = in.pts_us;
    out.is_keyframe = true; // Intra-only codec: every frame is self-contained.
    out.annexb.assign(bitstream_.data(), bitstream_.data() + total_size);
    out.packets.clear();
    out.packets.reserve(out_packets);
    for (size_t i = 0; i < out_packets; ++i)
        out.packets.emplace_back(packets[i].offset, packets[i].size);
    out.critical_packets = std::clamp<size_t>(critical_packets, 1, out_packets);
    return true;
#endif
}

void PyrowaveEncoder::shutdown() {
#ifdef ASL_HAS_PYROWAVE
    if (encoder_) {
        pyrowave_encoder_destroy(encoder_);
        encoder_ = nullptr;
    }
    if (device_) {
        pyrowave_device_destroy(device_);
        device_ = nullptr;
    }
#endif
    if (sws_) {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    sws_w_ = 0;
    sws_h_ = 0;
    w_ = 0;
    h_ = 0;
    yuv444_ = false;
    frame_bytes_ = 0;
    y_plane_.clear();
    u_plane_.clear();
    v_plane_.clear();
    bitstream_.clear();
    name_.clear();
}

bool is_video_codec_available(CodecPref codec, const EncoderOptions& options) {
    if (codec == CodecPref::Pyrowave)
        return PyrowaveEncoder::is_available(options);
    return FFmpegEncoder::is_codec_available(codec, options);
}

std::unique_ptr<IVideoEncoder> create_video_encoder(CodecPref codec) {
    if (codec == CodecPref::Pyrowave)
        return std::make_unique<PyrowaveEncoder>();
    return std::make_unique<FFmpegEncoder>();
}

} // namespace asl
