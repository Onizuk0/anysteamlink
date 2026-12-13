#pragma once
#include "input/mobile_touch.hpp"
#include "video/pipeline.hpp"
#ifdef _WIN32
#include "windows/input_codes.hpp"
#else
#include <linux/input.h>
#endif
#include <optional>
#include <span>
#include <set>

namespace asl {
enum class Device { Keyboard, Mouse, Pointer, Pad, Motion };
struct RumbleEffect { uint16_t low, high; uint32_t duration_ms; };
struct InputSink {
    virtual ~InputSink() = default;
    virtual void start(bool gamepad) = 0;
    virtual void gamepad(const GamepadState& state, const GamepadState& previous);
    virtual void stop_gamepad() {}
    virtual void emit(Device device, uint16_t type, uint16_t code, int value) = 0;
    virtual void stop() = 0;
    virtual void poll_rumble(const std::function<void(RumbleEffect)>&) {}
};
uint16_t linux_key(uint32_t usage);
inline constexpr uint16_t pad_buttons[] = {BTN_A,     BTN_B,      BTN_X,      BTN_Y,  BTN_SELECT, BTN_MODE,
                                           BTN_START, BTN_THUMBL, BTN_THUMBR, BTN_TL, BTN_TR};
inline constexpr uint16_t pad_axes[] = {ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y};
inline constexpr uint16_t mouse_buttons[] = {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA};

class RemoteInput {
  public:
    RemoteInput(InputSink& output, RemotePad::Reply reply, std::function<void(uint16_t)> pressed,
                mobile_touch::Send control = {}, bool enable_hid = true);
    ~RemoteInput();
    RemoteInput(const RemoteInput&) = delete;
    RemoteInput& operator=(const RemoteInput&) = delete;
    static bool is_device_list(std::span<const uint8_t>);
    void handle(uint8_t type, std::span<const uint8_t> bytes, Viewport view, int width, int height);
    void disable_gamepad();
    void poll_feedback() {
        sink_.poll_rumble([this](RumbleEffect effect) { if (hid) pad_.rumble(effect.low, effect.high, effect.duration_ms); });
    }
    bool hid = true, touch = true;

  private:
    void sync(Device d);
    void key(Device d, uint16_t code, bool down);
    void button(int button, bool down);
    void gamepad(GamepadState);
    InputSink& sink_;
    std::function<void(uint16_t)> pressed_;
    RemotePad pad_;
    mobile_touch::Send control_;
    std::set<std::pair<Device, uint16_t>> held_;
    GamepadState last_{};
    std::optional<uint64_t> finger_;
    bool left_ = false;
    float scroll_x_ = 0, scroll_y_ = 0;
};
} // namespace asl
