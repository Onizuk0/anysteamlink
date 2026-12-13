#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace asl {
using Key = std::array<uint8_t, 32>;
using Bytes = std::span<const uint8_t>;
bool valid_device_token(const Key& secret, uint64_t id, Bytes token);
bool valid_device_proof(const Key& secret, const Key& challenge, Bytes response);
bool valid_session_token(Bytes key, Bytes token);
// Plaintext includes the authenticated 8-byte sequence prefix.
bool open_control(Bytes key, uint64_t expected, Bytes wire, std::vector<uint8_t>& plain);
// CMsgRemoteDeviceStreamingRequest.pin is encrypted with the pairing secret.
// An empty field means the client has not asked the user for the PIN yet.
bool open_stream_pin(const Key& secret, Bytes wire, std::string& pin);
} // namespace asl
