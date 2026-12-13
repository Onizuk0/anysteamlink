#include "video/ffmpeg_encoder.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixfmt.h>
#include <libswscale/swscale.h>
}

namespace asl {
namespace {
std::vector<std::string> candidates_for(CodecPref codec, const EncoderOptions& opt) {
    if (codec == CodecPref::Auto)
        return {};
    std::string prefix = codec == CodecPref::AV1 ? "av1" : codec == CodecPref::HEVC ? "hevc" : "h264";
    std::vector<std::string> names;
    if (opt.hardware) {
        if (opt.nvidia)
            names.push_back(prefix + "_nvenc");
        if (opt.amd)
            names.push_back(prefix + "_amf");
        if (opt.intel)
            names.push_back(prefix + "_qsv");
    }
    names.push_back(codec == CodecPref::AV1 ? "libaom-av1" : codec == CodecPref::HEVC ? "libx265" : "libx264");
    return names;
}
} // namespace

std::string FFmpegEncoder::hardware_encoder(CodecPref codec) {
    FFmpegEncoder probe;
    probe.hardware_only_ = true;
    if (!probe.init(codec, 640, 360, {60, 1}, 2000, EncodeQuality::Balanced, LatencyMode::Low, {}))
        return {};
    return probe.encoder_name();
}

bool FFmpegEncoder::is_codec_available(CodecPref codec, const EncoderOptions& options) {
    // Probe with the same formats and low-delay options as the real session.
    FFmpegEncoder probe;
    return probe.init(codec, 640, 360, {60, 1}, 2000, EncodeQuality::Balanced, LatencyMode::Low, options);
}

bool FFmpegEncoder::init(CodecPref codec, int w, int h, FrameRate fps, int bitrate_kbps, EncodeQuality q,
                         LatencyMode lat, const EncoderOptions& options) {
    shutdown();
    if (options.hdr10 && codec != CodecPref::HEVC && codec != CodecPref::AV1) return false;
    if (w < 320 || w > 7680 || h < 240 || h > 4320 || (w & 1) || (h & 1) || fps.den <= 0 || fps.num < fps.den ||
        fps.num > 120LL * fps.den || bitrate_kbps <= 0 || bitrate_kbps > 150000)
        return false;
    w_ = w;
    h_ = h;
    int64_t bps = bitrate_kbps * 1000LL;
    for (const auto& sname : candidates_for(codec, options)) {
        if (hardware_only_ && sname.starts_with("lib")) continue;
        const AVCodec* enc = avcodec_find_encoder_by_name(sname.c_str());
        if (!enc)
            continue;
        AVCodecContext* c = avcodec_alloc_context3(enc);
        if (!c)
            continue;
        c->width = w_;
        c->height = h_;
        c->time_base = {fps.den, fps.num};
        c->framerate = {fps.num, fps.den};
        if (options.hdr10) {
            c->pix_fmt = sname.starts_with("lib") ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_P010LE;
            c->color_primaries = AVCOL_PRI_BT2020;
            c->color_trc = AVCOL_TRC_SMPTE2084;
            c->colorspace = AVCOL_SPC_BT2020_NCL;
            c->color_range = AVCOL_RANGE_MPEG;
        } else if (options.yuv444) {
            if (sname.ends_with("_qsv") || sname.ends_with("_amf")) {
                avcodec_free_context(&c);
                continue;
            }
            c->pix_fmt = AV_PIX_FMT_YUV444P;
        } else {
            c->pix_fmt = sname.ends_with("_qsv") || sname.ends_with("_amf") ? AV_PIX_FMT_NV12 : AV_PIX_FMT_YUV420P;
        }
        if (sname.starts_with("lib"))
            c->thread_count = options.software_threads;
        if (sname.ends_with("_qsv"))
            av_opt_set(c->priv_data, "async_depth", "1", 0);
        c->bit_rate = bps;
        c->rc_max_rate = bps;
        c->rc_buffer_size = static_cast<int>(bps / (lat == LatencyMode::UltraLow ? 10 : 4));
        c->gop_size = static_cast<int>((2LL * fps.num + fps.den - 1) / fps.den);
        c->max_b_frames = 0;
        c->flags |= AV_CODEC_FLAG_LOW_DELAY;
        if (codec != CodecPref::AV1)
            av_opt_set(c->priv_data, "forced-idr", "1", 0);

        if (sname.find("nvenc") != std::string::npos) {
            const char* pr = (q == EncodeQuality::Fast) ? "p1" : (q == EncodeQuality::Beautiful ? "p4" : "p2");
            av_opt_set(c->priv_data, "preset", pr, 0);
            av_opt_set(c->priv_data, "tune", "ull", 0);
            av_opt_set(c->priv_data, "rc", "cbr", 0);
            av_opt_set(c->priv_data, "zerolatency", "1", 0);
            av_opt_set(c->priv_data, "delay", "0", 0);
            av_opt_set(c->priv_data, "repeat_headers", "1", 0);
        } else if (sname == "libx264") {
            const char* pr = (q == EncodeQuality::Beautiful) ? "veryfast" : "ultrafast";
            av_opt_set(c->priv_data, "preset", pr, 0);
            av_opt_set(c->priv_data, "tune", "zerolatency", 0);
            av_opt_set(c->priv_data, "x264-params", "repeat-headers=1:scenecut=0", 0);
        } else if (sname == "libx265") {
            av_opt_set(c->priv_data, "preset", "ultrafast", 0);
            av_opt_set(c->priv_data, "tune", "zerolatency", 0);
            std::string params = "repeat-headers=1:bframes=0:log-level=error";
            if (options.software_threads)
                params += ":pools=" + std::to_string(options.software_threads) + ":frame-threads=1";
            av_opt_set(c->priv_data, "x265-params", params.c_str(), 0);
        } else if (sname == "libaom-av1") {
            av_opt_set(c->priv_data, "usage", "realtime", 0);
            av_opt_set(c->priv_data, "cpu-used", q == EncodeQuality::Beautiful ? "7" : "8", 0);
            av_opt_set(c->priv_data, "lag-in-frames", "0", 0);
            av_opt_set(c->priv_data, "row-mt", "1", 0);
        }

        if (avcodec_open2(c, enc, nullptr) == 0) {
            ctx_ = c;
            name_ = sname;
            break;
        }
        avcodec_free_context(&c);
    }
    if (!ctx_)
        return false;

    frame_ = av_frame_alloc();
    pkt_ = av_packet_alloc();
    if (!frame_ || !pkt_) {
        shutdown();
        return false;
    }
    frame_->format = ctx_->pix_fmt;
    frame_->color_primaries = ctx_->color_primaries;
    frame_->color_trc = ctx_->color_trc;
    frame_->colorspace = ctx_->colorspace;
    frame_->color_range = ctx_->color_range;
    frame_->width = w_;
    frame_->height = h_;
    if (av_frame_get_buffer(frame_, 32) < 0) {
        shutdown();
        return false;
    }
    codec_ = codec;
    fps_ = fps;
    quality_ = q;
    latency_ = lat;
    options_ = options;
    pts_ = 0;
    force_idr_.store(true);
    return true;
}

bool FFmpegEncoder::set_bitrate(int kbps) {
    if (!ctx_ || kbps <= 0 || kbps > 150000)
        return false;
    const int64_t bps = kbps * 1000LL;
    if (ctx_->bit_rate == bps)
        return true;
    if (name_ == "libx264" || name_.ends_with("_nvenc")) {
        ctx_->bit_rate = bps;
        ctx_->rc_max_rate = bps;
        ctx_->rc_buffer_size = static_cast<int>(bps / (latency_ == LatencyMode::UltraLow ? 10 : 4));
        return true;
    }
    // Other backends may read rate control only at avcodec_open2. Open the
    // replacement first, keeping the previous stream usable on failure.
    FFmpegEncoder next;
    auto options = options_;
    if (name_.starts_with("lib")) options.hardware = false;
    if (!next.init(codec_, w_, h_, fps_, kbps, quality_, latency_, options) || next.name_ != name_)
        return false;
    std::swap(ctx_, next.ctx_);
    std::swap(frame_, next.frame_);
    std::swap(pkt_, next.pkt_);
    pts_ = 0;
    request_keyframe();
    return true;
}

bool FFmpegEncoder::encode(const CapturedFrame& in, EncodedPacket& out) {
    if (!ctx_ || !frame_ || !pkt_ || in.rgba.empty() || in.width <= 0 || in.height <= 0)
        return false;
    if (in.width > INT32_MAX / 4 || in.rgba.size() < size_t(in.width) * in.height * 4)
        return false;
    if (options_.hdr10 != (in.format != CaptureFormat::Rgba8)) return false;
    const auto rgb = in.format == CaptureFormat::PqRgb10 ? AV_PIX_FMT_X2RGB10LE :
                     in.format == CaptureFormat::PqBgr10 ? AV_PIX_FMT_X2BGR10LE : AV_PIX_FMT_RGBA;
    auto view = Viewport::fit(in.width, in.height, w_, h_);
    if (!sws_ || sws_w_ != in.width || sws_h_ != in.height || sws_input_ != in.format) {
        if (sws_)
            sws_freeContext(sws_);
        sws_ = sws_getContext(in.width, in.height, rgb, view.width, view.height, ctx_->pix_fmt,
                              SWS_FAST_BILINEAR, nullptr, nullptr, nullptr);
        if (!sws_)
            return false;
        if (options_.hdr10) {
            const int* matrix = sws_getCoefficients(SWS_CS_BT2020);
            if (sws_setColorspaceDetails(sws_, matrix, 1, matrix, 0, 0, 1 << 16, 1 << 16) < 0) {
                sws_freeContext(sws_);
                sws_ = nullptr;
                return false;
            }
        }
        sws_input_ = in.format;
        sws_w_ = in.width;
        sws_h_ = in.height;
    }
    if (av_frame_make_writable(frame_) < 0)
        return false;
    const uint8_t* src_slices[1] = {in.rgba.data()};
    int src_stride[1] = {in.width * 4};
    uint8_t* dst[4] = {frame_->data[0], frame_->data[1], frame_->data[2], nullptr};
    if (view.width != w_ || view.height != h_) {
        const ptrdiff_t stride[4] = {frame_->linesize[0], frame_->linesize[1], frame_->linesize[2], 0};
        if (av_image_fill_black(dst, stride, ctx_->pix_fmt, AVCOL_RANGE_MPEG, w_, h_) < 0)
            return false;
        const int chroma_shift = (ctx_->pix_fmt == AV_PIX_FMT_YUV444P) ? 0 : 1;
        const int bytes_per_sample = options_.hdr10 ? 2 : 1;
        const bool interleaved = ctx_->pix_fmt == AV_PIX_FMT_NV12 || ctx_->pix_fmt == AV_PIX_FMT_P010LE;
        dst[0] += view.y * stride[0] + view.x * bytes_per_sample;
        dst[1] += (view.y >> chroma_shift) * stride[1] +
                  (interleaved ? view.x : (view.x >> chroma_shift)) * bytes_per_sample;
        if (dst[2])
            dst[2] += (view.y >> chroma_shift) * stride[2] + (view.x >> chroma_shift) * bytes_per_sample;
    }
    if (sws_scale(sws_, src_slices, src_stride, 0, in.height, dst, frame_->linesize) != view.height)
        return false;
    out.viewport = view;
    frame_->pts = pts_++;
    frame_->pict_type = force_idr_.exchange(false) ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;

    if (avcodec_send_frame(ctx_, frame_) < 0)
        return false;
    av_packet_unref(pkt_);
    if (avcodec_receive_packet(ctx_, pkt_) != 0)
        return false;
    out.pts_us = in.pts_us;
    out.is_keyframe = (pkt_->flags & AV_PKT_FLAG_KEY) != 0;
    out.annexb.assign(pkt_->data, pkt_->data + pkt_->size);
    return true;
}

void FFmpegEncoder::shutdown() {
    if (sws_) {
        sws_freeContext(sws_);
        sws_ = nullptr;
    }
    sws_w_ = 0;
    sws_h_ = 0;
    if (pkt_) {
        av_packet_free(&pkt_);
    }
    if (frame_) {
        av_frame_free(&frame_);
    }
    if (ctx_) {
        avcodec_free_context(&ctx_);
    }
    name_.clear();
}

} // namespace asl
