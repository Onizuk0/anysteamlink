#pragma once
#include "input/remote_input.hpp"
namespace asl {
class LinuxUinput final : public InputSink {
  public:
    ~LinuxUinput() override { stop(); }
    void start(bool gamepad = true) override;
    void stop_gamepad() override;
    void stop() override;
    void emit(Device, uint16_t, uint16_t, int) override;
    void poll_rumble(const std::function<void(RumbleEffect)>& send) override;

  private:
    bool create(Device device);
    std::array<int, 5> fds_{-1, -1, -1, -1, -1};
    std::array<std::optional<RumbleEffect>, 16> effects_{};
    int active_effect_ = -1;
    bool motion_attempted_ = false;
};
} // namespace asl
