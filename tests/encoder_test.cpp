#include "video/ffmpeg_encoder.hpp"
#include "video/pyrowave_encoder.hpp"
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>
#ifdef ASL_HAS_PYROWAVE
#include <vulkan/vulkan.h>
#include "pyrowave.h"
#endif
extern "C" {
#include <libavcodec/avcodec.h>
}
using namespace asl;
#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            std::fprintf(stderr, "Failed at %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)

int main(int argc, char** argv) {
    CHECK(argc == 2);
    auto codec = static_cast<CodecPref>(std::atoi(argv[1]));
    if (codec == CodecPref::Pyrowave) {
#ifndef ASL_HAS_PYROWAVE
        return 77;
#else
        EncoderOptions opt{true, 0};
        if (!PyrowaveEncoder::is_available(opt))
            return 77;
        CHECK(!PyrowaveEncoder::is_available(EncoderOptions{false, 0}));
        PyrowaveEncoder enc;
        auto open = [&](int width, FrameRate rate) {
            return enc.init(codec, width, 360, rate, 20000, EncodeQuality::Balanced, LatencyMode::Low, opt);
        };
        CHECK(!open(641, {60, 1}) && !open(640, {60, 0}) && !open(640, {121, 1}));
        CHECK(open(640, {60000, 1001}));
        CHECK(enc.encoder_name() == "pyrowave_vulkan");

        pyrowave_device dev = nullptr;
        CHECK(pyrowave_create_default_device(&dev) == PYROWAVE_SUCCESS && dev);
        pyrowave_decoder_create_info dinfo{};
        dinfo.device = dev;
        dinfo.width = 640;
        dinfo.height = 360;
        dinfo.chroma = PYROWAVE_CHROMA_SUBSAMPLING_420;
        pyrowave_decoder dec = nullptr;
        CHECK(pyrowave_decoder_create(&dinfo, &dec) == PYROWAVE_SUCCESS && dec);

        std::vector<uint8_t> dec_y(640 * 360), dec_u(320 * 180), dec_v(320 * 180);
        pyrowave_cpu_buffer out_buf{};
        out_buf.format = PYROWAVE_CPU_BUFFER_FORMAT_YUV420P;
        out_buf.width = 640;
        out_buf.height = 360;
        out_buf.data[0] = dec_y.data();
        out_buf.data[1] = dec_u.data();
        out_buf.data[2] = dec_v.data();
        out_buf.row_stride_in_bytes[0] = 640;
        out_buf.row_stride_in_bytes[1] = 320;
        out_buf.row_stride_in_bytes[2] = 320;
        out_buf.plane_size_in_bytes[0] = dec_y.size();
        out_buf.plane_size_in_bytes[1] = dec_u.size();
        out_buf.plane_size_in_bytes[2] = dec_v.size();

        CapturedFrame input;
        input.width = 960;
        input.height = 720;
        EncodedPacket empty;
        input.rgba.resize(1);
        CHECK(!enc.encode(input, empty));
        input.rgba.resize(960 * 720 * 4, 128);
        for (int i = 0; i < 6; ++i) {
            EncodedPacket out;
            if (i == 3) {
                CHECK(!enc.set_bitrate(0) && !enc.set_bitrate(500001));
                CHECK(enc.set_bitrate(12000));
            }
            CHECK(enc.encode(input, out));
            CHECK(out.is_keyframe && !out.annexb.empty());
            auto v = out.viewport;
            CHECK(v.x == 80 && v.y == 0 && v.width == 480 && v.height == 360);
            pyrowave_decoder_clear(dec);
            CHECK(pyrowave_decoder_push_packet(dec, out.annexb.data(), out.annexb.size()) == PYROWAVE_SUCCESS);
            CHECK(pyrowave_decoder_decode_is_ready(dec, false));
            CHECK(pyrowave_decoder_decode_cpu_buffer_synchronous(dec, &out_buf) == PYROWAVE_SUCCESS);
            const uint8_t* mid = dec_y.data() + 180 * 640;
            CHECK(mid[25] < 35 && mid[320] > 95 && mid[614] < 35);
        }
        pyrowave_decoder_destroy(dec);

        // Verify YUV 4:4:4 round-trip as well.
        EncoderOptions opt444 = opt;
        opt444.yuv444 = true;
        CHECK(PyrowaveEncoder::is_available(opt444));
        CHECK(enc.init(codec, 640, 360, {60, 1}, 40000, EncodeQuality::Balanced, LatencyMode::Low, opt444));
        dinfo.chroma = PYROWAVE_CHROMA_SUBSAMPLING_444;
        CHECK(pyrowave_decoder_create(&dinfo, &dec) == PYROWAVE_SUCCESS && dec);
        std::vector<uint8_t> y444(640 * 360), u444(640 * 360), v444(640 * 360);
        pyrowave_cpu_buffer buf444{};
        buf444.format = PYROWAVE_CPU_BUFFER_FORMAT_YUV444P;
        buf444.width = 640;
        buf444.height = 360;
        buf444.data[0] = y444.data();
        buf444.data[1] = u444.data();
        buf444.data[2] = v444.data();
        buf444.row_stride_in_bytes[0] = 640;
        buf444.row_stride_in_bytes[1] = 640;
        buf444.row_stride_in_bytes[2] = 640;
        buf444.plane_size_in_bytes[0] = y444.size();
        buf444.plane_size_in_bytes[1] = u444.size();
        buf444.plane_size_in_bytes[2] = v444.size();
        input.width = 960;
        input.height = 720;
        input.rgba.assign(960 * 720 * 4, 128);
        EncodedPacket out444;
        CHECK(enc.encode(input, out444));
        pyrowave_decoder_clear(dec);
        CHECK(pyrowave_decoder_push_packet(dec, out444.annexb.data(), out444.annexb.size()) == PYROWAVE_SUCCESS);
        CHECK(pyrowave_decoder_decode_is_ready(dec, false));
        CHECK(pyrowave_decoder_decode_cpu_buffer_synchronous(dec, &buf444) == PYROWAVE_SUCCESS);
        CHECK(y444[180 * 640 + 25] < 35 && y444[180 * 640 + 320] > 95 && y444[180 * 640 + 614] < 35);
        pyrowave_decoder_destroy(dec);
        pyrowave_device_destroy(dev);

        // Verify rate control responds to bitrate changes.
        CHECK(enc.init(codec, 320, 240, {30, 1}, 60000, EncodeQuality::Fast, LatencyMode::Low, opt));
        input.width = 320;
        input.height = 240;
        input.rgba.resize(320 * 240 * 4);
        std::mt19937 rng(31);
        for (auto& value : input.rgba) value = rng();
        EncodedPacket high_pkt, low_pkt;
        CHECK(enc.encode(input, high_pkt));
        CHECK(enc.set_bitrate(8000));
        CHECK(enc.encode(input, low_pkt));
        std::printf("pyrowave_vulkan: %zu -> %zu bytes\n", high_pkt.annexb.size(), low_pkt.annexb.size());
        CHECK(low_pkt.annexb.size() > 0 && low_pkt.annexb.size() * 2 < high_pkt.annexb.size());
        return 0;
#endif
    }
    auto id = codec == CodecPref::H264   ? AV_CODEC_ID_H264
              : codec == CodecPref::HEVC ? AV_CODEC_ID_HEVC
                                         : AV_CODEC_ID_AV1;
    const char* name = codec == CodecPref::H264 ? "libx264" : codec == CodecPref::HEVC ? "libx265" : "libaom-av1";
    auto* decoder = avcodec_find_decoder(id);
    if (!decoder || !avcodec_find_encoder_by_name(name))
        return 77;
    EncoderOptions opt{false, 2};
    FFmpegEncoder enc;
    CHECK(FFmpegEncoder::is_codec_available(codec, opt));
    auto open = [&](int width, FrameRate rate) {
        return enc.init(codec, width, 360, rate, 1500, EncodeQuality::Fast, LatencyMode::Low, opt);
    };
    CHECK(!open(641, {60, 1}) && !open(640, {60, 0}) && !open(640, {121, 1}));
    CHECK(open(640, {60000, 1001}));
    CHECK(enc.encoder_name() == name);
    auto* ctx = avcodec_alloc_context3(decoder);
    CHECK(ctx);
    ctx->thread_count = 1;
    CHECK(avcodec_open2(ctx, decoder, nullptr) == 0);
    AVFrame* frame = av_frame_alloc();
    AVPacket* packet = av_packet_alloc();
    CHECK(frame && packet);
    CapturedFrame input;
    input.width = 960;
    input.height = 720;
    EncodedPacket empty;
    input.rgba.resize(1);
    CHECK(!enc.encode(input, empty));
    input.rgba.resize(960 * 720 * 4, 128);
    int decoded = 0;
    for (int i = 0; i < 6; ++i) {
        EncodedPacket out;
        if (i == 3) {
            CHECK(!enc.set_bitrate(0) && !enc.set_bitrate(150001));
            CHECK(enc.set_bitrate(1200));
            enc.request_keyframe();
        }
        CHECK(enc.encode(input, out));
        auto v = out.viewport;
        CHECK(v.x == 80 && v.y == 0 && v.width == 480 && v.height == 360);
        CHECK(v.source_x(0.125f, 640) == 0 && v.source_x(0.5f, 640) == 0.5f && v.source_x(0.9f, 640) == 1);
        CHECK(v.source_y(0.5f, 360) == 0.5f);
        if (i == 0 || i == 3)
            CHECK(out.is_keyframe);
        CHECK(av_new_packet(packet, out.annexb.size()) == 0);
        std::copy(out.annexb.begin(), out.annexb.end(), packet->data);
        CHECK(avcodec_send_packet(ctx, packet) == 0);
        av_packet_unref(packet);
        while (avcodec_receive_frame(ctx, frame) == 0) {
            CHECK(frame->width == 640 && frame->height == 360);
            auto* mid = frame->data[0] + 180 * frame->linesize[0];
            CHECK(mid[25] < 30 && mid[320] > 100 && mid[614] < 30);
            ++decoded;
            av_frame_unref(frame);
        }
    }
    CHECK(decoded >= 5);
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);

    if (codec == CodecPref::HEVC) {
        EncoderOptions hdr = opt;
        hdr.hdr10 = true;
        if (FFmpegEncoder::is_codec_available(codec, hdr)) {
            CHECK(enc.init(codec, 640, 360, {30, 1}, 4000, EncodeQuality::Fast, LatencyMode::Low, hdr));
            input.format = CaptureFormat::PqRgb10;
            // 10-bit neutral RGB. Keep letterboxing in the conversion path.
            for (size_t i = 0; i < input.rgba.size(); i += 4) {
                const uint32_t rgb = (512 << 20) | (512 << 10) | 512;
                for (int b = 0; b < 4; ++b) input.rgba[i + b] = rgb >> (8 * b);
            }
            EncodedPacket out;
            CHECK(enc.encode(input, out));
            AVCodecContext* hdr_decoder = avcodec_alloc_context3(decoder);
            AVFrame* hdr_frame = av_frame_alloc();
            AVPacket* hdr_packet = av_packet_alloc();
            CHECK(hdr_decoder && hdr_frame && hdr_packet && avcodec_open2(hdr_decoder, decoder, nullptr) == 0);
            CHECK(av_new_packet(hdr_packet, out.annexb.size()) == 0);
            std::copy(out.annexb.begin(), out.annexb.end(), hdr_packet->data);
            CHECK(avcodec_send_packet(hdr_decoder, hdr_packet) == 0);
            CHECK(avcodec_receive_frame(hdr_decoder, hdr_frame) == 0);
            CHECK(hdr_frame->format == AV_PIX_FMT_YUV420P10LE);
            CHECK(hdr_frame->color_trc == AVCOL_TRC_SMPTE2084 && hdr_frame->color_primaries == AVCOL_PRI_BT2020);
            av_packet_free(&hdr_packet);
            av_frame_free(&hdr_frame);
            avcodec_free_context(&hdr_decoder);
            tone_map_to_sdr(input);
            CHECK(input.format == CaptureFormat::Rgba8 && input.rgba[0] == input.rgba[1] &&
                  input.rgba[0] > 100 && input.rgba[0] < 240 && input.rgba[3] == 255);
        }
    }

    // Compare actual packet sizes with identical, changing high-entropy input.
    CHECK(enc.init(codec, 320, 240, {30, 1}, 6000, EncodeQuality::Fast, LatencyMode::Low, opt));
    input.width = 320;
    input.height = 240;
    input.rgba.resize(320 * 240 * 4);
    auto sample = [&]() {
        std::mt19937 rng(31);
        size_t total = 0;
        for (int i = 0; i < 36; ++i) {
            for (auto& value : input.rgba) value = rng();
            EncodedPacket out;
            CHECK(enc.encode(input, out));
            if (i >= 12) total += out.annexb.size();
        }
        return total;
    };
    auto high = sample();
    CHECK(enc.set_bitrate(500));
    auto low = sample();
    std::printf("%s: %zu -> %zu bytes\n", name, high, low);
    CHECK(low > 0 && low * 2 < high);

    EncoderOptions opt444 = opt;
    opt444.yuv444 = true;
    if (FFmpegEncoder::is_codec_available(codec, opt444)) {
        CHECK(enc.init(codec, 320, 240, {30, 1}, 4000, EncodeQuality::Fast, LatencyMode::Low, opt444));
        input.width = 320;
        input.height = 240;
        input.rgba.assign(320 * 240 * 4, 128);
        EncodedPacket out444;
        CHECK(enc.encode(input, out444) && !out444.annexb.empty());
    }
}
