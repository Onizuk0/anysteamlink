#include "protocol/search_probe.hpp"
#include "protocol/socket.hpp"
#ifndef _WIN32
#include "protocol/lan_discovery.hpp"
#endif
#include "protobuf/discovery.pb-c.h"
#include <algorithm>
#include <cstring>

namespace asl {
namespace {
uint16_t be16(const uint8_t* p) {
    return (uint16_t(p[0]) << 8) | p[1];
}
uint32_t le32(const uint8_t* p) {
    return p[0] | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
} // namespace
bool parse_search(std::span<const uint8_t> packet, SearchEndpoint& source) {
    constexpr uint8_t magic[] = {255, 255, 255, 255, 0x21, 0x4c, 0x5f, 0xa0};
    if (packet.size() < 44 || packet.size() > 2048 || packet[0] != 0x45 || packet[9] != IPPROTO_UDP ||
        be16(&packet[2]) != packet.size() || (be16(&packet[6]) & 0x3fff) || !packet[12] || packet[12] == 127 ||
        packet[12] >= 224 || be16(&packet[20]) < 1024 || be16(&packet[22]) != steam_port ||
        be16(&packet[24]) != packet.size() - 20 ||
        !std::equal(std::begin(magic), std::end(magic), packet.begin() + 28))
        return false;
    const auto* wire = packet.data() + 28;
    const auto hlen = le32(wire + 8);
    if (hlen > packet.size() - 44)
        return false;
    const auto blen = le32(wire + 12 + hlen);
    if (blen != packet.size() - 44 - hlen)
        return false;
    auto* h = cmsg_remote_client_broadcast_header__unpack(nullptr, hlen, wire + 12);
    if (!h)
        return false;
    const bool search = h->has_msg_type && h->msg_type == k_ERemoteClientBroadcastMsgDiscovery;
    cmsg_remote_client_broadcast_header__free_unpacked(h, nullptr);
    if (!search)
        return false;
    auto* probe = cmsg_remote_client_broadcast_discovery__unpack(nullptr, blen, wire + 16 + hlen);
    if (!probe)
        return false;
    cmsg_remote_client_broadcast_discovery__free_unpacked(probe, nullptr);
    source = {};
    std::memcpy(&source.ip, &packet[12], 4);
    std::memcpy(&source.port, &packet[20], 2);
    return true;
}
} // namespace asl
