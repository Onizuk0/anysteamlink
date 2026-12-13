#pragma once
#include "protobuf/remoteplay.pb-c.h"
#include <atomic>
#include <functional>
#include <span>
#include <array>
#include <opus/opus.h>

namespace asl {
constexpr int sample_rate = 48000;
constexpr int audio_frame = 480; // 10 ms per channel
using Samples = std::span<const int16_t>;
using AudioPacket = std::span<const uint8_t>;
using AudioConsumer = std::function<void(Samples)>;
using AudioSource = std::function<void(int, const std::atomic<bool>&, const AudioConsumer&)>;
void capture_monitor(int channels, const std::atomic<bool>& running, const AudioConsumer& consume);

constexpr int audio_channel_limit(int channels) {
    return channels >= 8 ? 8 : channels >= 6 ? 6 : channels >= 2 ? 2 : channels >= 1 ? 1 : 0;
}
struct AudioFormat {
    EStreamAudioCodec codec = k_EStreamAudioCodecNone;
    int channels = 0;
};
AudioFormat negotiate_audio(int limit, const CNegotiationSetConfigMsg& message);

// Zero means video-only.
int opus_channels(int limit, const CNegotiationSetConfigMsg& message);

class OpusStream {
  public:
    explicit OpusStream(int channels);
    ~OpusStream();
    OpusStream(const OpusStream&) = delete;
    OpusStream& operator=(const OpusStream&) = delete;
    bool ready() const { return encoder_ != nullptr; }
    void push(Samples input, const std::function<void(AudioPacket)>& send);

  private:
    OpusEncoder* encoder_ = nullptr;
    size_t frame_size_, used_ = 0;
    std::array<int16_t, 2 * audio_frame> pcm_{};
    std::array<uint8_t, 1275> packet_{};
};
} // namespace asl
