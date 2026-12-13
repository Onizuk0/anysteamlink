#include "input/linux_uinput.hpp"
#include <fcntl.h>
#include <linux/uinput.h>
#include <unistd.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <algorithm>

namespace asl {
namespace {
bool setup(int fd, Device dev) {
    uinput_setup info{};
    info.id.bustype = BUS_USB;
    info.id.vendor = 0x28de;
    info.id.product = 0x11f0 + int(dev);
    info.id.version = 1;
    const char* names[] = {"Keyboard", "Mouse", "Absolute Pointer", "Gamepad", "Motion Sensors"};
    std::snprintf(info.name, sizeof(info.name), "AnySteamLink %s", names[int(dev)]);
    bool ok = true;
    auto enable = [&](unsigned long command, int value) {
        if (ioctl(fd, command, value) < 0)
            ok = false;
    };
    auto absolute = [&](uint16_t code, int low, int high, int resolution = 0) {
        enable(UI_SET_ABSBIT, code);
        uinput_abs_setup axis{};
        axis.code = code;
        axis.absinfo.minimum = low;
        axis.absinfo.maximum = high;
        axis.absinfo.resolution = resolution;
        if (ioctl(fd, UI_ABS_SETUP, &axis) < 0)
            ok = false;
    };
    if (dev != Device::Motion) enable(UI_SET_EVBIT, EV_KEY);
    switch (dev) {
    case Device::Keyboard:
        for (int i = 0; i < 232; ++i)
            if (auto key = linux_key(i))
                enable(UI_SET_KEYBIT, key);
        enable(UI_SET_EVBIT, EV_REP);
        break;
    case Device::Mouse:
        for (auto key : mouse_buttons)
            enable(UI_SET_KEYBIT, key);
        enable(UI_SET_EVBIT, EV_REL);
        for (auto rel : {REL_X, REL_Y, REL_WHEEL, REL_HWHEEL})
            enable(UI_SET_RELBIT, rel);
        break;
    case Device::Pointer:
        enable(UI_SET_KEYBIT, BTN_LEFT);
        enable(UI_SET_EVBIT, EV_ABS);
        absolute(ABS_X, 0, 65535);
        absolute(ABS_Y, 0, 65535);
        break;
    case Device::Motion:
        enable(UI_SET_PROPBIT, INPUT_PROP_ACCELEROMETER);
        enable(UI_SET_EVBIT, EV_MSC);
        enable(UI_SET_MSCBIT, MSC_TIMESTAMP);
        enable(UI_SET_EVBIT, EV_ABS);
        for (int axis = 0; axis < 3; ++axis) {
            absolute(ABS_X + axis, -32768, 32767, 1670);
            absolute(ABS_RX + axis, -32768, 32767, 16);
        }
        break;
    case Device::Pad:
        enable(UI_SET_EVBIT, EV_FF);
        enable(UI_SET_FFBIT, FF_RUMBLE);
        info.ff_effects_max = 16;
        enable(UI_SET_EVBIT, EV_ABS);
        for (auto key : pad_buttons)
            enable(UI_SET_KEYBIT, key);
        for (auto code : pad_axes) {
            if (code == ABS_HAT0X || code == ABS_HAT0Y)
                absolute(code, -1, 1);
            else
                absolute(code, code == ABS_Z || code == ABS_RZ ? 0 : -32768, 32767);
        }
        break;
    }
    return ok && ioctl(fd, UI_DEV_SETUP, &info) == 0 && ioctl(fd, UI_DEV_CREATE) == 0;
}
} // namespace
bool LinuxUinput::create(Device device) {
    const int flags = device == Device::Pad ? O_RDWR : O_WRONLY;
    const int fd = open("/dev/uinput", flags | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        std::fprintf(stderr, "[ASL/Input] Cannot open /dev/uinput (%s). Check device permissions.\n", strerror(errno));
        return false;
    }
    if (!setup(fd, device)) {
        std::fprintf(stderr, "[ASL/Input] Device %d setup failed (%s)\n", int(device), strerror(errno));
        close(fd);
        return false;
    }
    fds_[int(device)] = fd;
    return true;
}

void LinuxUinput::start(bool gamepad) {
    stop();
    for (auto device : {Device::Keyboard, Device::Mouse, Device::Pointer})
        create(device);
    if (gamepad) create(Device::Pad);
}

void LinuxUinput::poll_rumble(const std::function<void(RumbleEffect)>& send) {
    const int fd = fds_[int(Device::Pad)];
    if (fd < 0) return;
    for (int i = 0; i < 32; ++i) {
        input_event event{};
        if (read(fd, &event, sizeof(event)) != sizeof(event)) break;
        if (event.type == EV_UINPUT && event.code == UI_FF_UPLOAD) {
            uinput_ff_upload upload{};
            upload.request_id = event.value;
            if (ioctl(fd, UI_BEGIN_FF_UPLOAD, &upload) < 0) continue;
            const auto& effect = upload.effect;
            upload.retval = -EINVAL;
            if (effect.type == FF_RUMBLE && effect.id >= 0 && size_t(effect.id) < effects_.size()) {
                effects_[effect.id] = RumbleEffect{effect.u.rumble.strong_magnitude, effect.u.rumble.weak_magnitude,
                                                   effect.replay.length};
                upload.retval = 0;
            }
            ioctl(fd, UI_END_FF_UPLOAD, &upload);
        } else if (event.type == EV_UINPUT && event.code == UI_FF_ERASE) {
            uinput_ff_erase erase{};
            erase.request_id = event.value;
            if (ioctl(fd, UI_BEGIN_FF_ERASE, &erase) < 0) continue;
            erase.retval = -EINVAL;
            if (erase.effect_id < effects_.size()) {
                effects_[erase.effect_id].reset();
                if (active_effect_ == int(erase.effect_id)) {
                    send({});
                    active_effect_ = -1;
                }
                erase.retval = 0;
            }
            ioctl(fd, UI_END_FF_ERASE, &erase);
        } else if (event.type == EV_FF && event.code < effects_.size()) {
            if (event.value > 0 && effects_[event.code]) {
                auto effect = *effects_[event.code];
                effect.duration_ms = std::min(uint64_t(effect.duration_ms) * event.value, uint64_t(65535));
                send(effect);
                active_effect_ = event.code;
            } else if (event.value == 0 && active_effect_ == event.code) {
                send({});
                active_effect_ = -1;
            }
        }
    }
}

void LinuxUinput::emit(Device dev, uint16_t type, uint16_t code, int value) {
    if (dev == Device::Motion && !motion_attempted_) {
        motion_attempted_ = true;
        create(dev);
    }
    auto& fd = fds_[int(dev)];
    if (fd < 0)
        return;
    input_event e{};
    e.type = type;
    e.code = code;
    e.value = value;
    ssize_t n;
    do {
        n = write(fd, &e, sizeof(e));
    } while (n < 0 && errno == EINTR);
    if (n != sizeof(e)) {
        std::fprintf(stderr, "[ASL/Input] Dropping failed virtual device %d\n", int(dev));
        ioctl(fd, UI_DEV_DESTROY);
        close(fd);
        fd = -1;
    }
}
void LinuxUinput::stop_gamepad() {
    effects_.fill(std::nullopt);
    active_effect_ = -1;
    motion_attempted_ = false;
    for (auto d : {Device::Pad, Device::Motion}) {
        auto& fd = fds_[int(d)];
        if (fd < 0) continue;
        ioctl(fd, UI_DEV_DESTROY);
        close(fd);
        fd = -1;
    }
}
void LinuxUinput::stop() {
    stop_gamepad();
    for (auto& fd : fds_)
        if (fd >= 0) {
            ioctl(fd, UI_DEV_DESTROY);
            close(fd);
            fd = -1;
        }
}
} // namespace asl
