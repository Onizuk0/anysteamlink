#pragma once

#include "audio/audio.hpp"
#include <deque>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace asl {
class RemoteMicrophone {
public:
    ~RemoteMicrophone() { stop(); }
    bool start(std::string sink, const CStartAudioDataMsg& config);
    void stop();
    void receive(uint8_t channel, std::span<const uint8_t> frame);

private:
    void play(std::string sink, int channels);
    std::atomic<bool> running_{false};
    std::thread worker_;
    std::mutex mutex_;
    std::deque<std::vector<uint8_t>> packets_;
    std::optional<uint16_t> last_frame_;
    uint8_t channel_ = 0;
};
}
