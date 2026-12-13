#include "protocol/negotiation.hpp"
#include <stdbool.h>
#include "protobuf/pb_utils.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <limits>

using namespace asl;
#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            std::fprintf(stderr, "Failed at %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)
constexpr auto h264 = k_EStreamVideoCodecH264, hevc = k_EStreamVideoCodecHEVC, av1 = k_EStreamVideoCodecAV1;
static_assert(av1 == 8 && k_EStreamVideoCodecPyrowave == 9);
bool available(CodecPref, const EncoderOptions&) {
    return true;
}

struct Client {
    VideoSettings host;
    IncomingStreamSession req;
    CNegotiationSetConfigMsg msg = CNEGOTIATION_SET_CONFIG_MSG__INIT;
    CNegotiatedConfig selected = CNEGOTIATED_CONFIG__INIT;
    CStreamingClientCaps caps = CSTREAMING_CLIENT_CAPS__INIT;
    CStreamingClientConfig config = CSTREAMING_CLIENT_CONFIG__INIT;
    EStreamVideoCodec supported[3]{h264, hevc, av1};
    Client() {
        msg.config = &selected;
        msg.streaming_client_config = &config;
        msg.streaming_client_caps = &caps;
        caps.n_supported_video_codecs = 3;
        caps.supported_video_codecs = supported;
    }
    auto profiles() { return negotiate_video(host, req, advertise_video(host, available), msg); }
    VideoProfile first() {
        auto p = profiles();
        CHECK(!p.empty());
        return p.front();
    }
};

void codecs() {
    Client c;
    for (int mask = 0; mask < 8; ++mask) {
        c.host.allow_h264 = mask & 1;
        c.host.allow_hevc = mask & 2;
        c.host.allow_av1 = mask & 4;
        for (int i = 0; i < 3; ++i) {
            PROTOBUF_C_SET_VALUE(c.selected, selected_video_codec, c.supported[i]);
            auto p = c.profiles();
            CHECK(p.empty() == (mask == 0));
            if (mask & (1 << i))
                CHECK(p.front().wire_codec == c.supported[i]);
            for (auto& v : p)
                CHECK(mask & (1 << (int(v.codec) - 1)));
        }
    }
    PROTOBUF_C_SET_VALUE(c.config, enable_video_hevc, true);
    PROTOBUF_C_SET_VALUE(c.selected, selected_video_codec, h264);
    CHECK(c.first().wire_codec == h264);
    PROTOBUF_C_SET_VALUE(c.selected, selected_video_codec, av1);
    CHECK(c.first().wire_codec == av1);
    PROTOBUF_C_SET_VALUE(c.config, enable_video_av1, false);
    CHECK(c.first().wire_codec == hevc);
    c.caps.n_supported_video_codecs = 1;
    CHECK(c.first().wire_codec == h264);
    c.host.allow_h264 = false;
    CHECK(c.profiles().empty());
    c.host.allow_h264 = true;
    c.supported[0] = k_EStreamVideoCodecPyrowave;
    PROTOBUF_C_SET_VALUE(c.selected, selected_video_codec, k_EStreamVideoCodecPyrowave);
    PROTOBUF_C_SET_VALUE(c.config, enable_video_pyrowave, true);
    CHECK(c.profiles().empty()); // Disabled by default on host.
    c.host.allow_pyrowave = true;
    c.host.max_bitrate_kbps = 300000;
    {
        auto p = c.first();
        CHECK(p.wire_codec == k_EStreamVideoCodecPyrowave && p.codec == CodecPref::Pyrowave);
        CHECK(p.max_kbps == 300000 && p.initial_kbps == 200000);
    }
    PROTOBUF_C_SET_VALUE(c.config, enable_video_pyrowave, false);
    CHECK(c.profiles().empty());
    c.host.allow_pyrowave = false;
    c.host.max_bitrate_kbps = 50000;
    PROTOBUF_C_SET_VALUE(c.config, enable_video_pyrowave, true);
    c.caps.n_supported_video_codecs = 2;
    CHECK(c.first().wire_codec == hevc);
    auto only =
        advertise_video(c.host, [](CodecPref codec, const EncoderOptions&) { return codec == CodecPref::H264; });
    CHECK(only.size() == 1 && only.front() == h264);
    CHECK(negotiate_video(c.host, c.req, only, c.msg).empty());
    c.msg = CNEGOTIATION_SET_CONFIG_MSG__INIT;
    CHECK(c.first().wire_codec == h264);
    c.msg.streaming_client_config = &c.config;
    PROTOBUF_C_SET_VALUE(c.config, enable_video_streaming, false);
    CHECK(c.profiles().empty());
}

void color_modes() {
    Client c;
    c.host.allow_pyrowave = true;
    c.host.encoder.yuv444 = true;
    c.supported[0] = k_EStreamVideoCodecPyrowave;
    auto offer = advertise_video(c.host, [](CodecPref codec, const EncoderOptions& options) {
        CHECK(options.yuv444 == (codec == CodecPref::Pyrowave));
        return true;
    });
    CHECK(offer.size() == 4);
    auto profiles = c.profiles();
    CHECK(profiles.size() == 3 && profiles.front().encoder.yuv444);
    CHECK(!profiles[1].encoder.yuv444 && !profiles[2].encoder.yuv444);
    uint8_t value = 0;
    ProtobufCMessageUnknownField field{39, PROTOBUF_C_WIRE_TYPE_VARINT, 1, &value};
    c.config.base.unknown_fields = &field;
    c.config.base.n_unknown_fields = 1;
    CHECK(!c.first().encoder.yuv444);
    value = 1;
    CHECK(c.first().encoder.yuv444);
    c.host.encoder.yuv444 = false;
    CHECK(!c.first().encoder.yuv444);
    c.host.encoder.hardware = false;
    CHECK(advertise_video(c.host, available).size() == 3);
    CHECK(negotiate_video(c.host, c.req, offer, c.msg).size() == 2);
    c.host.allow_hevc = c.host.allow_av1 = false;
    CHECK(!c.host.hdr_codec_enabled() && !c.host.pyrowave_enabled());
    c.host.encoder.yuv444 = true;
    c.supported[0] = h264;
    CHECK(c.first().codec == CodecPref::H264 && !c.first().encoder.yuv444);
}

void limits() {
    Client c;
    PROTOBUF_C_SET_VALUE(c.config, desired_resolution_x, 1920);
    PROTOBUF_C_SET_VALUE(c.config, desired_resolution_y, 1080);
    PROTOBUF_C_SET_VALUE(c.config, desired_framerate_numerator, 60000);
    PROTOBUF_C_SET_VALUE(c.config, desired_framerate_denominator, 1001);
    PROTOBUF_C_SET_VALUE(c.config, quality, k_EStreamQualityFast);
    PROTOBUF_C_SET_VALUE(c.caps, disable_nvidia_hardware_encoding, true);
    auto p = c.first();
    CHECK(p.fps.num == 60000 && p.fps.den == 1001 && p.quality == EncodeQuality::Fast && !p.encoder.nvidia);
    c.req.max_w = 1280;
    c.req.max_h = 1024;
    c.req.fps_num = 30000;
    c.req.fps_den = 1001;
    p = c.first();
    CHECK(p.width == 1280 && p.height == 720 && p.fps.num == 30000 && p.fps.den == 1001);
    c.host.max_fps = 24;
    c.host.quality = EncodeQuality::Beautiful;
    c.host.max_height = 540;
    p = c.first();
    CHECK(p.width == 960 && p.height == 540 && p.fps.num == 24 && p.fps.den == 1);
    CHECK(p.quality == EncodeQuality::Beautiful);
    c.config.desired_framerate_denominator = 0;
    CHECK(c.profiles().empty());
    c.config.desired_framerate_denominator = 1;
    c.config.desired_resolution_y = 100;
    CHECK(c.profiles().empty());
    c.config.desired_resolution_x = c.config.desired_resolution_y = UINT32_MAX;
    c.config.desired_framerate_numerator = UINT32_MAX;
    p = c.first();
    CHECK(p.width == 540 && p.height == 540 && p.fps.num == 24);
    c.config.desired_resolution_x = 961;
    c.config.desired_resolution_y = 541;
    p = c.first();
    CHECK(p.width % 2 == 0 && p.height % 2 == 0 && p.width <= 961 && p.height <= 540);
}

void extra_limits() {
    Client c;
    PROTOBUF_C_SET_VALUE(c.config, desired_resolution_x, 3840);
    PROTOBUF_C_SET_VALUE(c.config, desired_resolution_y, 2160);
    PROTOBUF_C_SET_VALUE(c.config, desired_framerate_numerator, 144);
    CHECK(c.first().fps.num == 120);
    CStreamVideoMode m = CSTREAM_VIDEO_MODE__INIT;
    m.width = 2560;
    m.height = 1440;
    PROTOBUF_C_SET_VALUE(m, refresh_rate_numerator, 90000);
    PROTOBUF_C_SET_VALUE(m, refresh_rate_denominator, 1000);
    CStreamVideoLimit display = CSTREAM_VIDEO_LIMIT__INIT, quality = CSTREAM_VIDEO_LIMIT__INIT;
    display.mode = &m;
    PROTOBUF_C_SET_VALUE(quality, burst_bitrate_kbps, 7000);
    c.config.display_limit = &display;
    c.config.quality_limit = &quality;
    auto p = c.first();
    CHECK(p.fps.num == 90 && p.fps.den == 1 && p.width == 2560 && p.height == 1440 && p.max_kbps == 7000);
    c.host.codec = CodecPref::AV1;
    CHECK(c.first().wire_codec == av1);
    c.host.allow_av1 = false;
    CHECK(c.first().wire_codec == hevc);
    PROTOBUF_C_SET_VALUE(c.config, enable_video_hevc, false);
    CHECK(c.first().wire_codec == h264);
    c.config.desired_framerate_numerator = 1;
    PROTOBUF_C_SET_VALUE(c.config, desired_framerate_denominator, UINT32_MAX);
    CHECK(c.profiles().empty());
}

void rates() {
    Client c;
    PROTOBUF_C_SET_VALUE(c.config, desired_bitrate_kbps, -1);
    PROTOBUF_C_SET_VALUE(c.caps, maximum_decode_bitrate_kbps, 12000);
    CHECK(c.first().max_kbps == 12000);
    PROTOBUF_C_SET_VALUE(c.caps, maximum_burst_bitrate_kbps, 11000);
    c.config.desired_bitrate_kbps = 0;
    CHECK(c.first().max_kbps == 11000);
    CStreamVideoLimit limit = CSTREAM_VIDEO_LIMIT__INIT;
    PROTOBUF_C_SET_VALUE(limit, codec, av1);
    PROTOBUF_C_SET_VALUE(limit, bitrate_kbps, 9000);
    CStreamVideoMode mode = CSTREAM_VIDEO_MODE__INIT;
    mode.width = 1280;
    mode.height = 720;
    PROTOBUF_C_SET_VALUE(mode, refresh_rate, 25);
    limit.mode = &mode;
    CStreamVideoLimit* list[] = {&limit};
    c.config.decoder_limit = list;
    c.config.n_decoder_limit = 1;
    PROTOBUF_C_SET_VALUE(c.selected, selected_video_codec, av1);
    auto p = c.first();
    CHECK(p.max_kbps == 9000 && p.width == 1280 && p.height == 720 && p.fps.num == 25);
    PROTOBUF_C_SET_VALUE(c.selected, selected_video_codec, h264);
    CHECK(c.first().max_kbps == 11000);
    limit.has_codec = false;
    c.config.n_decoder_limit = 0;
    c.config.runtime_limit = &limit;
    CHECK(c.first().max_kbps == 9000);
    c.config.desired_bitrate_kbps = 1500;
    p = c.first();
    CHECK(p.initial_kbps == 1500 && p.min_kbps == 1500 && p.max_kbps == 1500);
    BitrateController low(p, 0);
    CHECK(low.update(100, true) == 1500 && low.update(5000, false) == 1500);
    c.config.desired_bitrate_kbps = 8000;
    BitrateController rate(c.first(), 0);
    CHECK(rate.update(100, true) == 6800);
    CHECK(rate.update(3099, false) == 6800);
    CHECK(rate.update(3100, false) == 8000);
    for (int i = 0; i < 20; ++i)
        rate.update(3200 + i, true);
    CHECK(rate.target() == 6800);
    CHECK(rate.update(3699, true) == 6800);
    CHECK(rate.update(3700, true) == 5780);
    for (int i = 1; i <= 10; ++i)
        rate.update(3700 + i * 500, true);
    CHECK(rate.target() == 4000);
    CHECK(rate.update(11699, false) == 4000);
    CHECK(rate.update(11700, false) == 6000);
    CHECK(rate.update(13700, false) == 8000);
    c.host.auto_bitrate = false;
    BitrateController fixed(c.first(), 0);
    CHECK(fixed.update(100, true) == 8000 && fixed.update(6000, false) == 8000);
}

int main() {
    codecs();
    color_modes();
    limits();
    extra_limits();
    rates();
}
