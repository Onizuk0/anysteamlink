#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace asl {
// SwitchLink ACKs everything through confirmed. The first bitmap bit is base,
// the first packet *after* a gap. Never infer loss from trailing zero padding.
std::vector<uint16_t> missing_packets(uint16_t base, std::span<const uint8_t> feedback);

struct MediaPacket {
    uint64_t sent = 0;
    uint16_t id = 0, fragment = 0;
    uint8_t type = 0, retries = 0;
    std::vector<uint8_t> body;
};

// Owned by one session, accessed under its send mutex.
class MediaHistory {
  public:
    MediaHistory(size_t capacity, uint64_t lifetime_ms) : slots_(capacity), lifetime_(lifetime_ms) {}
    void remember(uint64_t now, uint16_t id, uint8_t type, uint16_t fragment, std::span<const uint8_t> body);
    std::vector<MediaPacket> repair(uint64_t now, uint16_t base, std::span<const uint16_t> missing);
    void clear();

  private:
    std::vector<MediaPacket> slots_;
    uint64_t lifetime_;
    MediaPacket* recent(uint64_t now, uint16_t id);
};

// One systematic Cauchy erasure code group, including the 8-byte wire headers.
class FecGroup {
  public:
    bool encode(std::span<const uint8_t> frame);
    size_t count() const { return count_; }
    std::span<const uint8_t> packet(size_t i) const { return {bytes_.data() + i * stride_, stride_}; }

  private:
    std::vector<uint8_t> bytes_;
    size_t count_ = 0, stride_ = 0;
};
} // namespace asl
