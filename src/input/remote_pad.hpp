#pragma once
#include "protobuf/hiddevices.pb-c.h"
#include <array>
#include <functional>
#include <string>
#include <span>

namespace asl {
struct GamepadState {
    std::array<int16_t, 6> axes{};
    uint16_t buttons = 0;
    std::array<int16_t, 3> gyro{}, accel{};
    uint32_t sensor_time_us = 0;
    bool gyro_present = false, accel_present = false;
};
class RemotePad {
  public:
    using Reply = std::function<void(const CHIDMessageToRemote&)>;
    using Apply = std::function<void(GamepadState)>;
    RemotePad(Reply reply, Apply apply) : reply_(std::move(reply)), apply_(std::move(apply)) {}
    void handle(const CHIDMessageFromRemote&);
    void reset();
    void rumble(uint16_t low, uint16_t high, uint32_t duration_ms);
    bool mobile() const { return mobile_; }

  private:
    void send(CHIDMessageToRemote&);
    void write(std::span<uint8_t>);
    void open(CHIDMessageFromRemote__UpdateDeviceList&);
    void accept(const CHIDMessageFromRemote__RequestResponse&);
    bool decode(const CHIDDeviceInputReport&);
    void resync();
    Reply reply_;
    Apply apply_;
    std::string path_;
    uint32_t request_ = 0, opening_ = 0, device_ = 0;
    std::array<uint8_t, 56> previous_{};
    bool mobile_ = false;
    bool synced_ = false, requested_ = false;
};
} // namespace asl
