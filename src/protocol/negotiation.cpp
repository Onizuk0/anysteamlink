#include "protocol/negotiation.hpp"
#include <algorithm>
#include <climits>
#include <numeric>

namespace asl {
namespace {
struct Codec {
    CodecPref local;
    EStreamVideoCodec wire;
    bool VideoSettings::* enabled;
};
constexpr Codec codecs[] = {
    {CodecPref::Pyrowave, k_EStreamVideoCodecPyrowave, &VideoSettings::allow_pyrowave},
    {CodecPref::HEVC, k_EStreamVideoCodecHEVC, &VideoSettings::allow_hevc},
    {CodecPref::AV1, k_EStreamVideoCodecAV1, &VideoSettings::allow_av1},
    {CodecPref::H264, k_EStreamVideoCodecH264, &VideoSettings::allow_h264},
};

bool supports(EStreamVideoCodec codec, EStreamVideoCodec selected, const CStreamingClientConfig& c,
              const CStreamingClientCaps& caps) {
    if (codec == k_EStreamVideoCodecPyrowave && c.has_enable_video_pyrowave && !c.enable_video_pyrowave)
        return false;
    if (codec == k_EStreamVideoCodecHEVC && c.has_enable_video_hevc && !c.enable_video_hevc)
        return false;
    if (codec == k_EStreamVideoCodecAV1 && c.has_enable_video_av1 && !c.enable_video_av1)
        return false;
    if (caps.n_supported_video_codecs) {
        auto* begin = caps.supported_video_codecs;
        return std::find(begin, begin + caps.n_supported_video_codecs, codec) !=
               begin + caps.n_supported_video_codecs;
    }
    // Legacy clients may send only the selected codec and opt-in flags.
    if (selected == codec)
        return true;
    if (codec == k_EStreamVideoCodecPyrowave)
        return c.has_enable_video_pyrowave && c.enable_video_pyrowave;
    if (codec == k_EStreamVideoCodecHEVC)
        return (c.has_enable_video_hevc && c.enable_video_hevc) || caps.supports_video_hevc_obsolete;
    if (codec == k_EStreamVideoCodecAV1)
        return c.has_enable_video_av1 && c.enable_video_av1;
    return selected == k_EStreamVideoCodecNone;
}

struct Limits {
    uint32_t width = 7680, height = 4320;
    int bitrate = 500000;
    FrameRate fps{120, 1};
    bool has_rate = false;
    bool valid = true;

    void size(uint32_t w, uint32_t h) {
        if (w)
            width = std::min(width, w);
        if (h)
            height = std::min(height, h);
    }
    void rate(uint32_t n, uint32_t d) {
        if (!n)
            return;
        // Compare before reduction in 64 bits, including UINT32_MAX inputs.
        if (!d || n < d) {
            valid = false;
            return;
        }
        has_rate = true;
        if (uint64_t(n) * fps.den >= uint64_t(fps.num) * d)
            return;
        auto g = std::gcd(n, d);
        if (n / g > INT_MAX) {
            valid = false;
            return;
        }
        fps = {int(n / g), int(d / g)};
    }
    void kbps(int value) {
        if (value > 0)
            bitrate = std::min(bitrate, value);
    }
    void apply(const CStreamVideoLimit* limit, EStreamVideoCodec codec) {
        if (!limit || (limit->has_codec && limit->codec != k_EStreamVideoCodecNone && limit->codec != codec))
            return;
        if (limit->has_bitrate_kbps)
            kbps(limit->bitrate_kbps);
        if (limit->has_burst_bitrate_kbps)
            kbps(limit->burst_bitrate_kbps);
        if (auto* m = limit->mode) {
            size(m->width, m->height);
            if (m->has_refresh_rate_numerator && m->refresh_rate_numerator)
                rate(m->refresh_rate_numerator, m->has_refresh_rate_denominator ? m->refresh_rate_denominator : 1);
            else if (m->has_refresh_rate)
                rate(m->refresh_rate, 1);
        }
    }
    void fit(uint32_t w, uint32_t h) {
        size(w, h);
        if (uint64_t(width) * h > uint64_t(height) * w)
            width = uint64_t(height) * w / h;
        else
            height = uint64_t(width) * h / w;
        width &= ~1u;
        height &= ~1u;
    }
};
} // namespace

std::vector<EStreamVideoCodec> advertise_video(const VideoSettings& host, CodecProbe probe) {
    std::vector<EStreamVideoCodec> offer;
    for (auto codec : codecs) {
        if (codec.local == CodecPref::Pyrowave && !host.pyrowave_enabled()) continue;
        if (host.*codec.enabled && probe(codec.local, host.options_for(codec.local))) {
            // Old INI files may contain a preference. Never override an explicit switch.
            if (host.codec == codec.local)
                offer.insert(offer.begin(), codec.wire);
            else
                offer.push_back(codec.wire);
        }
    }
    return offer;
}

std::vector<VideoProfile> negotiate_video(const VideoSettings& host, const IncomingStreamSession& req,
                                          std::span<const EStreamVideoCodec> offer,
                                          const CNegotiationSetConfigMsg& msg) {
    const CStreamingClientConfig defaults = CSTREAMING_CLIENT_CONFIG__INIT;
    const CStreamingClientCaps no_caps = CSTREAMING_CLIENT_CAPS__INIT;
    const auto& c = msg.streaming_client_config ? *msg.streaming_client_config : defaults;
    const auto& caps = msg.streaming_client_caps ? *msg.streaming_client_caps : no_caps;
    if (c.has_enable_video_streaming && !c.enable_video_streaming)
        return {};
    const auto selected = msg.config && msg.config->has_selected_video_codec ? msg.config->selected_video_codec
                                                                             : k_EStreamVideoCodecNone;
    auto quality = host.quality;
    if (quality == EncodeQuality::Auto)
        quality = c.has_quality && c.quality >= k_EStreamQualityFast && c.quality <= k_EStreamQualityBeautiful
                      ? static_cast<EncodeQuality>(c.quality)
                      : EncodeQuality::Balanced;

    uint32_t w = c.has_desired_resolution_x ? c.desired_resolution_x : 0;
    uint32_t h = c.has_desired_resolution_y ? c.desired_resolution_y : 0;
    Limits base;
    base.size(host.max_width, host.max_height);
    base.size(std::max(0, req.max_w), std::max(0, req.max_h));
    base.size(w, h);
    if (req.fps_num > 0)
        base.rate(req.fps_num, std::max(0, req.fps_den));
    if (c.has_desired_framerate_numerator)
        base.rate(c.desired_framerate_numerator,
                  c.has_desired_framerate_denominator ? c.desired_framerate_denominator : 1);
    if (!base.has_rate)
        base.rate(60, 1);
    base.rate(host.max_fps, 1);
    base.kbps(host.max_bitrate_kbps);
    if (c.has_desired_bitrate_kbps)
        base.kbps(c.desired_bitrate_kbps);
    if (caps.has_maximum_decode_bitrate_kbps)
        base.kbps(caps.maximum_decode_bitrate_kbps);
    if (caps.has_maximum_burst_bitrate_kbps)
        base.kbps(caps.maximum_burst_bitrate_kbps);

    // Older clients omit the field. An explicit opt-out always wins.
    bool client_pyrowave_yuv444 = true;
    int client_pyrowave_kbps = 0;
    for (unsigned u = 0; u < c.base.n_unknown_fields; ++u) {
        const auto& uf = c.base.unknown_fields[u];
        if (uf.wire_type != PROTOBUF_C_WIRE_TYPE_VARINT || uf.len == 0 || !uf.data)
            continue;
        uint64_t val = 0;
        unsigned shift = 0;
        for (size_t b = 0; b < uf.len && shift < 64; ++b, shift += 7) {
            val |= uint64_t(uf.data[b] & 0x7F) << shift;
            if ((uf.data[b] & 0x80) == 0)
                break;
        }
        if (uf.tag == 39) // pyrowave_yuv444
            client_pyrowave_yuv444 = (val != 0);
        else if (uf.tag == 40) { // pyrowave_bitrate_kbps (int32)
            const auto signed_val = static_cast<int32_t>(val);
            if (signed_val > 0)
                client_pyrowave_kbps = signed_val;
        }
    }

    std::vector<VideoProfile> profiles;
    for (auto wire : offer) {
        auto codec = std::find_if(std::begin(codecs), std::end(codecs), [&](auto v) { return v.wire == wire; });
        if (codec == std::end(codecs) || !(host.*codec->enabled) || !supports(wire, selected, c, caps))
            continue;
        auto lim = base;
        auto codec_enc = host.options_for(codec->local);
        codec_enc.nvidia &= !caps.disable_nvidia_hardware_encoding;
        codec_enc.intel &= !caps.disable_intel_hardware_encoding;
        codec_enc.amd &= !caps.disable_amd_hardware_encoding;
        if (wire == k_EStreamVideoCodecPyrowave) {
            if (!host.pyrowave_enabled()) continue;
            codec_enc.yuv444 &= client_pyrowave_yuv444;
            if (client_pyrowave_kbps > 0)
                lim.kbps(client_pyrowave_kbps);
        } else {
            lim.kbps(150000);
        }
        lim.apply(c.display_limit, wire);
        lim.apply(c.quality_limit, wire);
        lim.apply(c.runtime_limit, wire);
        for (size_t i = 0; i < c.n_decoder_limit; ++i)
            lim.apply(c.decoder_limit[i], wire);
        if (w && h)
            lim.fit(w, h);
        else if (req.max_w > 0 && req.max_h > 0)
            lim.fit(req.max_w, req.max_h);
        else
            lim.fit(1920, 1080);
        if (!lim.valid || lim.width < 320 || lim.height < 240)
            continue;
        int floor = std::min(host.min_bitrate_kbps, lim.bitrate);
        const int target_start = wire == k_EStreamVideoCodecPyrowave ? 200000 : 50000;
        int start = host.auto_bitrate ? std::clamp(target_start, floor, lim.bitrate) : lim.bitrate;
        VideoProfile p{codec->local, wire,  int(lim.width), int(lim.height), lim.fps,          quality,
                       codec_enc,    floor, start,          lim.bitrate,     host.auto_bitrate};
        if (wire == selected)
            profiles.insert(profiles.begin(), p);
        else
            profiles.push_back(p);
    }
    return profiles;
}

int BitrateController::update(uint64_t now, bool loss) {
    if (!profile_.adaptive)
        return target_;
    if (loss) {
        next_increase_ = now + 3000;
        // Several feedback messages can describe one burst. They all delay
        // the next probe, but only one per half-second cuts the target.
        if (now < next_decrease_)
            return target_;
        next_decrease_ = now + 500;
        target_ = std::max(profile_.min_kbps, target_ * 85 / 100);
    } else if (now >= next_increase_) {
        next_increase_ = now + 2000;
        target_ = std::min(profile_.max_kbps, target_ + 2000);
    }
    return target_;
}
} // namespace asl
