#include "protocol/transport.hpp"
#include <algorithm>
#include <array>

namespace asl {
std::vector<uint16_t> missing_packets(uint16_t base, std::span<const uint8_t> feedback) {
    if (feedback.size() < 7 || feedback.size() > 46 || !(feedback[6] & 1))
        return {};
    const uint16_t confirmed = feedback[4] | (feedback[5] << 8);
    const uint16_t gap = base - confirmed - 1;
    if (!gap || gap > 1024)
        return {};
    constexpr size_t limit = 16;
    std::vector<uint16_t> lost;
    for (unsigned i = 1; i <= gap && lost.size() < limit; ++i)
        lost.push_back(confirmed + i);
    size_t last = 0;
    for (size_t i = 1; i < (feedback.size() - 6) * 8 && lost.size() < limit; ++i) {
        if (feedback[6 + i / 8] & (1u << (i % 8))) {
            for (size_t j = last + 1; j < i && lost.size() < limit; ++j)
                lost.push_back(base + j);
            last = i;
        }
    }
    return lost;
}

void MediaHistory::clear() {
    for (auto& slot : slots_)
        slot.body.clear();
}
void MediaHistory::remember(uint64_t now, uint16_t id, uint8_t type, uint16_t fragment,
                            std::span<const uint8_t> body) {
    auto& slot = slots_[id % slots_.size()];
    slot.id = id;
    slot.sent = now;
    slot.type = type;
    slot.fragment = fragment;
    slot.retries = 0;
    slot.body.assign(body.begin(), body.end());
}
MediaPacket* MediaHistory::recent(uint64_t now, uint16_t id) {
    auto& p = slots_[id % slots_.size()];
    return p.id == id && !p.body.empty() && now - p.sent <= lifetime_ ? &p : nullptr;
}
std::vector<MediaPacket> MediaHistory::repair(uint64_t now, uint16_t base, std::span<const uint16_t> missing) {
    std::vector<MediaPacket> result;
    if (recent(now, base)) {
        for (auto id : missing) {
            if (auto* p = recent(now, id); p && !p->retries) {
                ++p->retries;
                result.push_back(*p);
            }
        }
    }
    return result;
}

namespace {
// GF(256), primitive polynomial x^8 + x^4 + x^3 + x^2 + 1.
// Precompute the multiplier for each Cauchy denominator once.
struct Field {
    uint8_t divide[256][256]{};
    Field() {
        std::array<unsigned, 256> log{}, exp{};
        unsigned x = 1;
        for (unsigned i = 0; i < 255; ++i) {
            log[x] = i;
            exp[i] = x;
            x <<= 1;
            if (x & 256)
                x ^= 0x11d;
        }
        for (unsigned d = 1; d < 256; ++d)
            for (unsigned v = 1; v < 256; ++v)
                divide[d][v] = exp[(255 + log[v] - log[d]) % 255];
    }
};
} // namespace

bool FecGroup::encode(std::span<const uint8_t> frame) {
    count_ = 0;
    constexpr size_t max_shard = 1350 - 8;
    if (frame.empty() || frame.size() > max_shard * 251)
        return false;
    static const Field field;
    const size_t k = (frame.size() + max_shard - 1) / max_shard;
    const size_t m = std::min<size_t>(4, (k + 9) / 10);
    const size_t size = (frame.size() + k - 1) / k;
    stride_ = size + 8;
    count_ = k + m;
    bytes_.assign(stride_ * count_, 0);
    for (size_t i = 0; i < count_; ++i) {
        auto* p = bytes_.data() + stride_ * i;
        for (int b = 0; b < 4; ++b)
            p[b] = frame.size() >> (8 * b);
        p[4] = size & 255;
        p[5] = size >> 8;
        p[6] = m;
        if (i < k) {
            std::copy_n(frame.data() + i * size, std::min(size, frame.size() - i * size), p + 8);
        } else {
            for (size_t j = 0; j < k; ++j) {
                const auto& table = field.divide[(m + j) ^ (i - k)];
                const auto* src = bytes_.data() + j * stride_ + 8;
                for (size_t b = 0; b < size; ++b)
                    p[8 + b] ^= table[src[b]];
            }
        }
    }
    return true;
}
} // namespace asl
