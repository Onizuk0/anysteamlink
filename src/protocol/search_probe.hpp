#pragma once
#include <cstdint>
#include <span>

namespace asl {
struct SearchEndpoint {
    uint32_t ip; // network byte order
    uint16_t port;
    uint16_t reserved;
};
static_assert(sizeof(SearchEndpoint) == 8);

// An IPv4 broadcast from a Steam Link client. Never forward the packet
// contents or dispatch an authorization/streaming message on this path.
bool parse_search(std::span<const uint8_t> datagram, SearchEndpoint& source);
} // namespace asl
