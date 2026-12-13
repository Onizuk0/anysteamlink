#include "input/remote_input.hpp"
#include "protobuf/remoteplay.pb-c.h"
#include <cmath>

namespace asl {
// USB keyboard page, indexed by SDL scancode. No raw Linux key codes from the network.
uint16_t linux_key(uint32_t usage) {
#ifdef _WIN32
    // USB HID keyboard usages to Windows Set 1 scan codes. Bit 8 denotes an E0 prefix.
    static constexpr uint16_t keys[]{
        0,0,0,0,30,48,46,32,18,33,34,35,23,36,37,38,
        50,49,24,25,16,19,31,20,22,47,17,45,21,44,2,3,
        4,5,6,7,8,9,10,11,28,1,14,15,57,12,13,26,
        27,43,43,39,40,41,51,52,53,58,59,60,61,62,63,64,
        65,66,67,68,87,88,0x137,70,0,0x152,0x147,0x149,0x153,0x14f,0x151,0x14d,
        0x14b,0x150,0x148,69,0x135,55,74,78,0x11c,79,80,81,75,76,77,71,
        72,73,82,83,86,0x15d
    };
    static constexpr uint16_t mods[]{29,42,56,0x15b,0x11d,54,0x138,0x15c};
#else
    // clang-format off
    static constexpr uint16_t keys[] = {
        /*   0 */ 0, 0, 0, 0, KEY_A, KEY_B, KEY_C, KEY_D,
        /*   8 */ KEY_E, KEY_F, KEY_G, KEY_H, KEY_I, KEY_J, KEY_K, KEY_L,
        /*  16 */ KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R, KEY_S, KEY_T,
        /*  24 */ KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z, KEY_1, KEY_2,
        /*  32 */ KEY_3, KEY_4, KEY_5, KEY_6, KEY_7, KEY_8, KEY_9, KEY_0,
        /*  40 */ KEY_ENTER, KEY_ESC, KEY_BACKSPACE, KEY_TAB, KEY_SPACE, KEY_MINUS, KEY_EQUAL, KEY_LEFTBRACE,
        /*  48 */ KEY_RIGHTBRACE, KEY_BACKSLASH, KEY_BACKSLASH, KEY_SEMICOLON, KEY_APOSTROPHE, KEY_GRAVE, KEY_COMMA, KEY_DOT,
        /*  56 */ KEY_SLASH, KEY_CAPSLOCK, KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
        /*  64 */ KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12, KEY_SYSRQ, KEY_SCROLLLOCK,
        /*  72 */ KEY_PAUSE, KEY_INSERT, KEY_HOME, KEY_PAGEUP, KEY_DELETE, KEY_END, KEY_PAGEDOWN, KEY_RIGHT,
        /*  80 */ KEY_LEFT, KEY_DOWN, KEY_UP, KEY_NUMLOCK, KEY_KPSLASH, KEY_KPASTERISK, KEY_KPMINUS, KEY_KPPLUS,
        /*  88 */ KEY_KPENTER, KEY_KP1, KEY_KP2, KEY_KP3, KEY_KP4, KEY_KP5, KEY_KP6, KEY_KP7,
        /*  96 */ KEY_KP8, KEY_KP9, KEY_KP0, KEY_KPDOT, KEY_102ND, KEY_COMPOSE, 0, KEY_KPEQUAL,
        /* 104 */ KEY_F13, KEY_F14, KEY_F15, KEY_F16, KEY_F17, KEY_F18, KEY_F19, KEY_F20,
        /* 112 */ KEY_F21, KEY_F22, KEY_F23, KEY_F24,
    };
    // clang-format on
    static constexpr uint16_t mods[] = {KEY_LEFTCTRL,  KEY_LEFTSHIFT,  KEY_LEFTALT,  KEY_LEFTMETA,
                                        KEY_RIGHTCTRL, KEY_RIGHTSHIFT, KEY_RIGHTALT, KEY_RIGHTMETA};
#endif
    if (usage >= 224 && usage < 232)
        return mods[usage - 224];
    return usage < std::size(keys) ? keys[usage] : 0;
}

RemoteInput::RemoteInput(InputSink& output, RemotePad::Reply reply, std::function<void(uint16_t)> pressed,
                         mobile_touch::Send control, bool enable_hid)
    : sink_(output), pressed_(std::move(pressed)),
      pad_(std::move(reply), [this](GamepadState state) { gamepad(state); }), control_(std::move(control)) {
    hid = enable_hid;
    sink_.start(hid);
}
RemoteInput::~RemoteInput() {
    pad_.reset();
    for (auto [dev, code] : held_) {
        sink_.emit(dev, EV_KEY, code, 0);
        sync(dev);
    }
    sink_.stop();
}

void RemoteInput::sync(Device d) {
    sink_.emit(d, EV_SYN, SYN_REPORT, 0);
}
void RemoteInput::key(Device d, uint16_t code, bool down) {
    if (!code)
        return;
    bool changed = down ? held_.emplace(d, code).second : held_.erase({d, code}) != 0;
    if (!changed)
        return;
    sink_.emit(d, EV_KEY, code, down);
    sync(d);
}
void RemoteInput::button(int button, bool down) {
    switch (button) {
    case k_EStreamMouseButtonLeft:
        left_ = down;
        key(Device::Mouse, BTN_LEFT, left_ || finger_.has_value());
        break;
    case k_EStreamMouseButtonRight:
        key(Device::Mouse, BTN_RIGHT, down);
        break;
    case k_EStreamMouseButtonMiddle:
        key(Device::Mouse, BTN_MIDDLE, down);
        break;
    case k_EStreamMouseButtonX1:
        key(Device::Mouse, BTN_SIDE, down);
        break;
    case k_EStreamMouseButtonX2:
        key(Device::Mouse, BTN_EXTRA, down);
        break;
    }
}
void RemoteInput::disable_gamepad() {
    if (!hid) return;
    hid = false;
    pad_.reset();
    sink_.stop_gamepad();
}

void InputSink::gamepad(const GamepadState& state, const GamepadState& previous) {
    auto sync = [this](Device d) { emit(d, EV_SYN, SYN_REPORT, 0); };
    const uint16_t changed = state.buttons ^ previous.buttons;
    for (size_t i = 0; i < std::size(pad_buttons); ++i) {
        if (changed & (1u << i))
            emit(Device::Pad, EV_KEY, pad_buttons[i], (state.buttons >> i) & 1);
    }
    auto bit = [&](int i) { return (state.buttons >> i) & 1; };
    for (int i = 0; i < 6; ++i) {
        if (previous.axes[i] != state.axes[i])
            emit(Device::Pad, EV_ABS, pad_axes[i], state.axes[i]);
    }
    if (changed & (3 << 13))
        emit(Device::Pad, EV_ABS, ABS_HAT0X, bit(14) - bit(13));
    if (changed & (3 << 11))
        emit(Device::Pad, EV_ABS, ABS_HAT0Y, bit(12) - bit(11));
    if (changed || previous.axes != state.axes)
        sync(Device::Pad);
    if (state.gyro_present || state.accel_present) {
        for (int i = 0; i < 3; ++i) {
            if (state.gyro_present) emit(Device::Motion, EV_ABS, ABS_RX + i, state.gyro[i]);
            if (state.accel_present) emit(Device::Motion, EV_ABS, ABS_X + i, state.accel[i]);
        }
        if (state.sensor_time_us)
            emit(Device::Motion, EV_MSC, MSC_TIMESTAMP, static_cast<int32_t>(state.sensor_time_us));
        sync(Device::Motion);
    }
}

void RemoteInput::gamepad(GamepadState state) {
    const uint16_t changed = state.buttons ^ last_.buttons;
    for (int i : {4, 5}) state.axes[i] = std::max<int16_t>(0, state.axes[i]);
    sink_.gamepad(state, last_);
    last_ = state;
    if (pressed_ && (changed & state.buttons))
        pressed_(changed & state.buttons);
}

namespace {
template <typename Handler>
void read_hid(std::span<const uint8_t> bytes, Handler handler) {
    auto* wrapper = cremote_hidmsg__unpack(nullptr, bytes.size(), bytes.data());
    if (!wrapper) return;
    if (wrapper->has_data && wrapper->data.len) {
        auto* msg = chidmessage_from_remote__unpack(nullptr, wrapper->data.len, wrapper->data.data);
        if (msg) {
            handler(*msg);
            chidmessage_from_remote__free_unpacked(msg, nullptr);
        }
    }
    cremote_hidmsg__free_unpacked(wrapper, nullptr);
}
} // namespace

bool RemoteInput::is_device_list(std::span<const uint8_t> bytes) {
    bool list = false;
    read_hid(bytes, [&](const auto& msg) {
        list = msg.command_case == CHIDMESSAGE_FROM_REMOTE__COMMAND_UPDATE_DEVICE_LIST;
    });
    return list;
}

void RemoteInput::handle(uint8_t type, std::span<const uint8_t> bytes, Viewport view, int width, int height) {
    auto parse = [&](auto unpack, auto process) {
        auto* msg = unpack(nullptr, bytes.size(), bytes.data());
        if (!msg)
            return;
        process(*msg);
        protobuf_c_message_free_unpacked(&msg->base, nullptr);
    };
    auto position = [&](const auto& m) {
        if (!view.width || !view.height || !m.has_x_normalized || !m.has_y_normalized ||
            !std::isfinite(m.x_normalized) || !std::isfinite(m.y_normalized))
            return false;
        sink_.emit(Device::Pointer, EV_ABS, ABS_X, int(view.source_x(m.x_normalized, width) * 65535));
        sink_.emit(Device::Pointer, EV_ABS, ABS_Y, int(view.source_y(m.y_normalized, height) * 65535));
        sync(Device::Pointer);
        return true;
    };
    switch (type) {
    case k_EStreamControlInputKeyDown:
        parse(cinput_key_down_msg__unpack, [&](auto& m) { key(Device::Keyboard, linux_key(m.scancode), true); });
        break;
    case k_EStreamControlInputKeyUp:
        parse(cinput_key_up_msg__unpack, [&](auto& m) { key(Device::Keyboard, linux_key(m.scancode), false); });
        break;
    case k_EStreamControlInputMouseDown:
        parse(cinput_mouse_down_msg__unpack, [&](auto& m) { button(m.button, true); });
        break;
    case k_EStreamControlInputMouseUp:
        parse(cinput_mouse_up_msg__unpack, [&](auto& m) { button(m.button, false); });
        break;
    case k_EStreamControlInputMouseMotion:
        parse(cinput_mouse_motion_msg__unpack, [&](auto& m) {
            if (position(m))
                return;
            if (m.has_dx)
                sink_.emit(Device::Mouse, EV_REL, REL_X, std::clamp(m.dx, -32768, 32767));
            if (m.has_dy)
                sink_.emit(Device::Mouse, EV_REL, REL_Y, std::clamp(m.dy, -32768, 32767));
            if (m.has_dx || m.has_dy)
                sync(Device::Mouse);
        });
        break;
    case k_EStreamControlInputMouseWheel:
        parse(cinput_mouse_wheel_msg__unpack, [&](auto& m) {
            if (!std::isfinite(m.amount))
                return;
            auto amount = std::clamp(std::abs(m.amount), 0.f, 120.f);
            bool horizontal = m.direction == k_EStreamMouseWheelRight || m.direction == k_EStreamMouseWheelLeft;
            if (!horizontal && m.direction != k_EStreamMouseWheelUp && m.direction != k_EStreamMouseWheelDown)
                return;
            auto& value = horizontal ? scroll_x_ : scroll_y_;
            value += (m.direction == k_EStreamMouseWheelLeft || m.direction == k_EStreamMouseWheelDown) ? -amount
                                                                                                        : amount;
            if (int(value)) {
                sink_.emit(Device::Mouse, EV_REL, horizontal ? REL_HWHEEL : REL_WHEEL, int(value));
                value -= int(value);
                sync(Device::Mouse);
            }
        });
        break;
    case k_EStreamControlInputTouchFingerDown:
        if (touch)
            parse(cinput_touch_finger_down_msg__unpack, [&](auto& m) {
                if (!finger_ && position(m)) {
                    finger_ = m.fingerid;
                    key(Device::Mouse, BTN_LEFT, true);
                }
            });
        break;
    case k_EStreamControlInputTouchFingerMotion:
        if (touch)
            parse(cinput_touch_finger_motion_msg__unpack, [&](auto& m) {
                if (finger_ == m.fingerid)
                    position(m);
            });
        break;
    case k_EStreamControlInputTouchFingerUp:
        if (touch)
            parse(cinput_touch_finger_up_msg__unpack, [&](auto& m) {
                if (finger_ != m.fingerid)
                    return;
                if (!m.canceled)
                    position(m);
                finger_.reset();
                key(Device::Mouse, BTN_LEFT, left_);
            });
        break;
    case k_EStreamControlGetTouchConfigData:
        if (hid && pad_.mobile() && control_)
            mobile_touch::handle_request(bytes, control_);
        break;
    case k_EStreamControlRemoteHID:
        if (hid)
            read_hid(bytes, [&](const auto& msg) {
                const bool was_mobile = pad_.mobile();
                pad_.handle(msg);
                if (!was_mobile && pad_.mobile() && control_)
                    mobile_touch::announce(control_);
            });
        break;
    }
}
} // namespace asl
