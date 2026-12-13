#include "audio/audio.hpp"
#include <algorithm>

namespace asl {
int opus_channels(int limit, const CNegotiationSetConfigMsg& m) {
    if (limit <= 0)
        return 0;
    if (auto* c = m.streaming_client_config) {
        if (c->has_enable_audio_streaming && !c->enable_audio_streaming)
            return 0;
        if (c->has_audio_channels && c->audio_channels == 1)
            limit = 1;
    }
    const bool selected = m.config && m.config->has_selected_audio_codec;
    if (selected && m.config->selected_audio_codec == k_EStreamAudioCodecNone)
        return 0;
    auto* caps = m.streaming_client_caps;
    if (caps && caps->n_supported_audio_codecs) {
        auto* end = caps->supported_audio_codecs + caps->n_supported_audio_codecs;
        if (std::find(caps->supported_audio_codecs, end, k_EStreamAudioCodecOpus) == end)
            return 0;
    } else if (!selected || m.config->selected_audio_codec != k_EStreamAudioCodecOpus)
        return 0;
    return std::min(limit, 2);
}

AudioFormat negotiate_audio(int limit, const CNegotiationSetConfigMsg& m) {
    if (auto* c = m.streaming_client_config) {
        if (c->has_enable_audio_streaming && !c->enable_audio_streaming)
            return {};
        const int requested = c->has_audio_channels ? c->audio_channels : limit;
        const int channels = audio_channel_limit(std::min(limit, requested));
        if (channels >= 6 && (!m.config || !m.config->has_selected_audio_codec ||
                             m.config->selected_audio_codec != k_EStreamAudioCodecNone)) {
            const auto* caps = m.streaming_client_caps;
            const auto* codecs = caps ? caps->supported_audio_codecs : nullptr;
            const bool raw = codecs && std::find(codecs, codecs + caps->n_supported_audio_codecs,
                                                 k_EStreamAudioCodecRaw) != codecs + caps->n_supported_audio_codecs;
            if (raw || (m.config && m.config->has_selected_audio_codec && m.config->selected_audio_codec == k_EStreamAudioCodecRaw))
                return {k_EStreamAudioCodecRaw, channels};
        }
    }
    const int channels = opus_channels(limit, m);
    return {channels ? k_EStreamAudioCodecOpus : k_EStreamAudioCodecNone, channels};
}

OpusStream::OpusStream(int channels) : frame_size_(size_t(channels) * audio_frame) {
    if (channels != 1 && channels != 2)
        return;
    int error;
    encoder_ = opus_encoder_create(sample_rate, channels, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &error);
    if (encoder_) {
        opus_encoder_ctl(encoder_, OPUS_SET_BITRATE(channels * 64000));
        opus_encoder_ctl(encoder_, OPUS_SET_COMPLEXITY(5));
    }
}
OpusStream::~OpusStream() {
    if (encoder_)
        opus_encoder_destroy(encoder_);
}
void OpusStream::push(Samples input, const std::function<void(AudioPacket)>& send) {
    if (!ready())
        return;
    while (!input.empty()) {
        auto n = std::min(frame_size_ - used_, input.size());
        std::copy_n(input.begin(), n, pcm_.begin() + used_);
        used_ += n;
        input = input.subspan(n);
        if (used_ == frame_size_) {
            int len = opus_encode(encoder_, pcm_.data(), audio_frame, packet_.data(), packet_.size());
            used_ = 0;
            if (len > 0)
                send({packet_.data(), size_t(len)});
        }
    }
}
} // namespace asl
