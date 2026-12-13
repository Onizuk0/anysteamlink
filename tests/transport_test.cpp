#include "protocol/transport.hpp"
#include <cstdio>
#include <cstdlib>
using namespace asl;
#define CHECK(x)                                                                                                  \
    do {                                                                                                          \
        if (!(x)) {                                                                                               \
            std::fprintf(stderr, "Failed at %d: %s\n", __LINE__, #x);                                             \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)
int main() {
    std::vector<uint8_t> ack{0, 0, 0, 0, 253, 255, 0b00001001};
    CHECK(missing_packets(0, ack) == std::vector<uint16_t>({65534, 65535, 1, 2}));
    CHECK(missing_packets(65534, ack).empty());
    CHECK(missing_packets(65533, ack).empty());
    CHECK(missing_packets(100, ack).size() == 16);
    ack[6] = 2;
    CHECK(missing_packets(0, ack).empty());
    ack[6] = 1;
    ack.resize(47);
    CHECK(missing_packets(0, ack).empty());
    ack.resize(6);
    CHECK(missing_packets(0, ack).empty());
    MediaHistory h(8, 40);
    uint16_t ids[] = {65535, 65535, 1};
    h.remember(1, 65535, 4, 7, ack);
    CHECK(h.repair(5, 0, ids).empty());
    h.remember(2, 0, 3, 0, ack);
    auto result = h.repair(5, 0, ids);
    CHECK(result.size() == 1 && result[0].id == 65535 && result[0].fragment == 7 && result[0].body == ack &&
          result[0].type == 4);
    CHECK(h.repair(6, 0, ids).empty());
    h.remember(9, 1, 3, 0, ack);
    h.remember(10, 9, 3, 0, ack);
    CHECK(h.repair(10, 0, ids).empty());
    h.remember(11, 1, 3, 0, ack);
    h.remember(50, 2, 3, 0, ack);
    CHECK(h.repair(52, 2, ids).empty());
    h.remember(53, 1, 3, 0, ack);
    h.clear();
    CHECK(h.repair(54, 2, ids).empty());
    FecGroup group;
    CHECK(!group.encode({}));
    std::vector<uint8_t> bytes(1342 * 251, 123);
    CHECK(group.encode(bytes) && group.count() == 255 && group.packet(254).size() == 1350);
    bytes.push_back(0);
    CHECK(!group.encode(bytes) && !group.count());
    CHECK(group.encode(ack) && group.count() == 2);
    CHECK(std::equal(group.packet(0).begin(), group.packet(0).end(), group.packet(1).begin()));
}
