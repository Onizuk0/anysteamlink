#include "input/linux_uinput.hpp"
#include "protobuf/remoteplay.pb-c.h"
#include <linux/uinput.h>
#include <fcntl.h>
#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <deque>
using namespace asl;
#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            std::fprintf(stderr, "failed line %d: %s\n", __LINE__, #x);                                           \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)
namespace {
struct VirtualDevice {
    bool created = false;
    std::set<int> keys, relative;
    std::map<int, input_absinfo> axes;
    std::vector<input_event> events;
};
std::array<VirtualDevice, 5> devices;
std::deque<input_event> feedback;
int next_fd = 0, closed = 0;
bool denied = false, fail_write = false;
} // namespace
extern "C" {
int __wrap_open(const char* name, int flags, ...) {
    CHECK(std::strcmp(name, "/dev/uinput") == 0 && (flags & O_CLOEXEC));
    if (denied) {
        errno = EACCES;
        return -1;
    }
    return next_fd++;
}
int __wrap_close(int fd) {
    CHECK(!devices.at(fd).created);
    ++closed;
    return 0;
}
int __wrap_ioctl(int fd, unsigned long cmd, ...) {
    auto& dev = devices.at(fd);
    va_list args;
    va_start(args, cmd);
    if (cmd == UI_DEV_CREATE)
        dev.created = true;
    if (cmd == UI_DEV_DESTROY) {
        CHECK(dev.created);
        dev.created = false;
    }
    if (cmd == UI_BEGIN_FF_UPLOAD) {
        auto* upload = va_arg(args, uinput_ff_upload*);
        CHECK(upload->request_id == 12);
        upload->effect.type = FF_RUMBLE;
        upload->effect.id = 5;
        upload->effect.replay.length = 150;
        upload->effect.u.rumble.strong_magnitude = 8000;
        upload->effect.u.rumble.weak_magnitude = 500;
    }
    if (cmd == UI_END_FF_UPLOAD)
        CHECK(va_arg(args, uinput_ff_upload*)->retval == 0);
    if (cmd == UI_SET_KEYBIT)
        dev.keys.insert(va_arg(args, int));
    if (cmd == UI_SET_RELBIT)
        dev.relative.insert(va_arg(args, int));
    if (cmd == UI_ABS_SETUP) {
        auto* ax = va_arg(args, uinput_abs_setup*);
        dev.axes[ax->code] = ax->absinfo;
    }
    va_end(args);
    return 0;
}
ssize_t __wrap_read(int fd, void* data, size_t n) {
    CHECK(fd == 3 && n == sizeof(input_event));
    if (feedback.empty()) { errno = EAGAIN; return -1; }
    std::memcpy(data, &feedback.front(), n);
    feedback.pop_front();
    return n;
}
ssize_t __wrap_write(int fd, const void* data, size_t n) {
    CHECK(n == sizeof(input_event));
    auto& dev = devices.at(fd);
    CHECK(dev.created);
    if (fail_write) {
        errno = EIO;
        return -1;
    }
    auto event = *static_cast<const input_event*>(data);
    if (event.type == EV_KEY)
        CHECK(dev.keys.contains(event.code));
    if (event.type == EV_ABS)
        CHECK(dev.axes.contains(event.code));
    if (event.type == EV_REL)
        CHECK(dev.relative.contains(event.code));
    dev.events.push_back(event);
    return n;
}
}

int main() {
    LinuxUinput sink;
    auto& [keyboard, mouse, pointer, pad, motion] = devices;
    {
        RemoteInput input(sink, [](const auto&) {}, {});
        CHECK(next_fd == 4 && !closed);
        CHECK(keyboard.keys.contains(KEY_A) && keyboard.keys.contains(KEY_RIGHTSHIFT));
        CHECK(!keyboard.keys.contains(KEY_POWER));
        CHECK(mouse.keys.contains(BTN_MIDDLE) && mouse.relative.contains(REL_HWHEEL));
        CHECK(pointer.axes.at(ABS_Y).maximum == 65535);
        CHECK(pad.keys.contains(BTN_MODE) && pad.axes.at(ABS_RY).minimum == -32768);
        CHECK(pad.axes.at(ABS_Z).minimum == 0 && pad.axes.at(ABS_HAT0X).maximum == 1);
        auto send = [&](int type, const auto& msg) {
            std::vector<uint8_t> bytes(protobuf_c_message_get_packed_size(&msg.base));
            protobuf_c_message_pack(&msg.base, bytes.data());
            input.handle(type, bytes, {80, 0, 480, 360}, 640, 360);
        };
        CInputKeyDownMsg key = CINPUT_KEY_DOWN_MSG__INIT;
        key.scancode = UINT32_MAX;
        send(k_EStreamControlInputKeyDown, key);
        CHECK(keyboard.events.empty());
        key.scancode = 225;
        send(k_EStreamControlInputKeyDown, key);
        send(k_EStreamControlInputKeyDown, key);
        CHECK(keyboard.events.size() == 2 && keyboard.events[0].code == KEY_LEFTSHIFT &&
              keyboard.events[0].value == 1);
        CInputMouseMotionMsg m = CINPUT_MOUSE_MOTION_MSG__INIT;
        m.has_x_normalized = m.has_y_normalized = true;
        m.x_normalized = std::numeric_limits<float>::quiet_NaN();
        send(k_EStreamControlInputMouseMotion, m);
        CHECK(pointer.events.empty());
        m.x_normalized = 0.875f;
        send(k_EStreamControlInputMouseMotion, m);
        CHECK(pointer.events.size() == 3 && pointer.events[0].value == 65535);
        CInputMouseWheelMsg wheel = CINPUT_MOUSE_WHEEL_MSG__INIT;
        wheel.has_amount = true;
        wheel.amount = .5f;
        wheel.direction = k_EStreamMouseWheelLeft;
        send(k_EStreamControlInputMouseWheel, wheel);
        CHECK(mouse.events.empty());
        send(k_EStreamControlInputMouseWheel, wheel);
        CHECK(mouse.events.size() == 2 && mouse.events[0].value == -1);
        feedback.push_back(input_event{{}, EV_UINPUT, UI_FF_UPLOAD, 12});
        feedback.push_back(input_event{{}, EV_FF, 5, 2});
        feedback.push_back(input_event{{}, EV_FF, 5, 0});
        std::vector<RumbleEffect> effects;
        sink.poll_rumble([&](auto effect) { effects.push_back(effect); });
        CHECK(effects.size() == 2 && effects[0].low == 8000 && effects[0].high == 500);
        CHECK(effects[0].duration_ms == 300 && !effects[1].low && !effects[1].high);
        sink.emit(Device::Motion, EV_ABS, ABS_RX, -400);
        CHECK(motion.created && motion.axes.at(ABS_RX).resolution == 16);
        CHECK(motion.events.back().value == -400);
        fail_write = true;
        sink.emit(Device::Pad, EV_KEY, BTN_A, 1);
        CHECK(!pad.created && closed == 1);
        fail_write = false;
    }
    CHECK(keyboard.events.size() == 4 && keyboard.events[2].value == 0);
    CHECK(closed == 5);
    next_fd = 0;
    sink.start(false);
    CHECK(next_fd == 3 && keyboard.created && mouse.created && pointer.created && !pad.created);
    sink.stop();
    denied = true;
    sink.start();
    sink.emit(Device::Keyboard, EV_KEY, KEY_A, 1);
    CHECK(keyboard.events.size() == 4);
}
