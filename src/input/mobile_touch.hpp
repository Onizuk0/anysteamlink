#pragma once
#include "input/remote_pad.hpp"
#include <span>

namespace asl::mobile_touch {
constexpr size_t report_size = 40;
GamepadState decode(std::span<const uint8_t, report_size> raw);

// The sender serializes the borrowed message before returning.
using Send = std::function<void(uint8_t, const ProtobufCMessage&)>;
void announce(const Send& send);
void handle_request(std::span<const uint8_t> bytes, const Send& send);
} // namespace asl::mobile_touch
