#pragma once
#include "input/remote_pad.hpp"
#include <algorithm>

namespace asl {
// Wire layout of the Xbox 360 report accepted by ViGEmBus.
struct XboxReport {
    uint16_t buttons;
    uint8_t left_trigger, right_trigger;
    int16_t lx, ly, rx, ry;
    bool operator==(const XboxReport&) const = default;
};
static_assert(sizeof(XboxReport) == 12);

inline XboxReport xbox_report(const GamepadState& state) {
    // SDL order: ABXY, back/guide/start, sticks, shoulders, D-pad UDLR.
    constexpr uint16_t masks[]{0x1000, 0x2000, 0x4000, 0x8000, 0x0020, 0x0400, 0x0010, 0x0040,
                               0x0080, 0x0100, 0x0200, 0x0001, 0x0002, 0x0004, 0x0008};
    uint16_t buttons = 0;
    for (size_t i = 0; i < std::size(masks); ++i)
        if (state.buttons & (1u << i)) buttons |= masks[i];
    // Cancel opposite directions just like the Linux hat axes.
    if ((buttons & 3) == 3) buttons &= ~3;
    if ((buttons & 12) == 12) buttons &= ~12;
    auto trigger = [](int value) { return uint8_t((std::max(0, value) * 255 + 16383) / 32767); };
    auto up = [](int value) { return int16_t(std::min(-value, 32767)); };
    const auto& a = state.axes;
    return {buttons, trigger(a[4]), trigger(a[5]), a[0], up(a[1]), a[2], up(a[3])};
}
} // namespace asl
