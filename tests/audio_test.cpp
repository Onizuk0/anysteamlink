#include "audio/audio.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
using namespace asl;
#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x);                                           \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)
int main() {
    CNegotiationSetConfigMsg m = CNEGOTIATION_SET_CONFIG_MSG__INIT;
    CStreamingClientConfig cfg = CSTREAMING_CLIENT_CONFIG__INIT;
    CStreamingClientCaps caps = CSTREAMING_CLIENT_CAPS__INIT;
    CNegotiatedConfig choice = CNEGOTIATED_CONFIG__INIT;
    m.config = &choice;
    m.streaming_client_config = &cfg;
    m.streaming_client_caps = &caps;
    choice.has_selected_audio_codec = true;
    choice.selected_audio_codec = k_EStreamAudioCodecOpus;
    CHECK(opus_channels(0, m) == 0 && opus_channels(1, m) == 1 && opus_channels(2, m) == 2);
    cfg.has_audio_channels = true;
    cfg.audio_channels = 1;
    CHECK(opus_channels(2, m) == 1);
    cfg.audio_channels = 8;
    cfg.has_enable_audio_uncompressed = cfg.enable_audio_uncompressed = true;
    CHECK(opus_channels(2, m) == 2);
    cfg.has_enable_audio_streaming = true;
    cfg.enable_audio_streaming = false;
    CHECK(opus_channels(2, m) == 0);
    cfg.enable_audio_streaming = true;
    choice.selected_audio_codec = k_EStreamAudioCodecNone;
    CHECK(opus_channels(2, m) == 0);
    EStreamAudioCodec list[] = {k_EStreamAudioCodecRaw, k_EStreamAudioCodecOpus};
    caps.n_supported_audio_codecs = 1;
    caps.supported_audio_codecs = list;
    choice.selected_audio_codec = k_EStreamAudioCodecRaw;
    CHECK(opus_channels(2, m) == 0);
    caps.n_supported_audio_codecs = 2;
    CHECK(opus_channels(2, m) == 2);

    CHECK(!OpusStream(8).ready());
    cfg.audio_channels = 8;
    CHECK(negotiate_audio(8, m).codec == k_EStreamAudioCodecRaw);
    CHECK(negotiate_audio(8, m).channels == 8 && negotiate_audio(6, m).channels == 6);
    CHECK(negotiate_audio(2, m).codec == k_EStreamAudioCodecOpus);
    caps.supported_audio_codecs = list + 1;
    caps.n_supported_audio_codecs = 1;
    choice.selected_audio_codec = k_EStreamAudioCodecOpus;
    CHECK(negotiate_audio(8, m).channels == 2);
    cfg.enable_audio_streaming = false;
    CHECK(negotiate_audio(8, m).channels == 0);
    for (int ch : {1, 2}) {
        OpusStream enc(ch);
        CHECK(enc.ready());
        int error = 0;
        auto* dec = opus_decoder_create(sample_rate, ch, &error);
        CHECK(dec && error == OPUS_OK);
        std::array<int16_t, 2880> input{};
        for (size_t i = 0; i < input.size(); ++i)
            input[i] = int16_t(12000 * std::sin(0.08 * (i / ch)));
        int packets = 0;
        auto submit = [&](AudioPacket data) {
            CHECK(data.size() <= 1275);
            int16_t pcm[960]{};
            CHECK(opus_decode(dec, data.data(), data.size(), pcm, 480, 0) == 480);
            CHECK(*std::max_element(pcm, pcm + 480 * ch) > 2000);
            packets++;
        };
        enc.push(Samples(input).first(103), submit);
        CHECK(packets == 0);
        enc.push(Samples(input).subspan(103), submit);
        CHECK(packets == 6 / ch);
        opus_decoder_destroy(dec);
    }
}
