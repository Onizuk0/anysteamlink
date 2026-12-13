#include "protocol/search_probe.hpp"
#include <arpa/inet.h>
#include <cstdlib>
#include <cstdio>
#include <vector>

#define CHECK(condition)                                                                                          \
    do {                                                                                                          \
        if (!(condition)) {                                                                                       \
            std::fprintf(stderr, "Failed at %d: %s\n", __LINE__, #condition);                                     \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)
int main() {
    // IPv4, ephemeral port 39404 -> 27036, Steam discovery with seq_num=1.
    std::vector<uint8_t> packet{0x45, 0, 0,   50,  0,   1,   0x40, 0,    64,   17,   0,    0, 192,
                                168,  1, 12,  255, 255, 255, 255,  0x99, 0xec, 0x69, 0x9c, 0, 30,
                                0,    0, 255, 255, 255, 255, 0x21, 0x4c, 0x5f, 0xa0, 4,    0, 0,
                                0,    8, 37,  16,  0,   2,   0,    0,    0,    8,    1};
    asl::SearchEndpoint peer{};
    CHECK(asl::parse_search(packet, peer));
    CHECK(peer.ip == inet_addr("192.168.1.12") && ntohs(peer.port) == 39404 && !peer.reserved);
    for (size_t length = 0; length < packet.size(); ++length)
        CHECK(!asl::parse_search({packet.data(), length}, peer));
    for (int byte : {0, 3, 6, 9, 22, 25, 28, 35, 36, 39, 44, 47, 49}) {
        auto invalid = packet;
        invalid[byte] ^= 0xff;
        CHECK(!asl::parse_search(invalid, peer));
    }
    for (int type = 1; type <= 16; ++type) {
        packet[43] = type;
        CHECK(!asl::parse_search(packet, peer));
    }
}
