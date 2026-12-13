// Direct wire test: the SwitchLink library accepts an empty ConnectACK body,
// while the Steam Link receiver requires exactly four bytes after stripping CRC.
#include "protocol/udp_session.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <poll.h>
#include <unistd.h>

#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Line %d: %s\n", __LINE__, #x); std::abort(); } } while (0)

namespace {
using Packet = std::vector<uint8_t>;

// Independent CRC32C so a shared error in the host and client cannot pass.
uint32_t crc32c(const Packet& data) {
    uint32_t crc = 0xffffffff;
    for (auto byte : data) {
        crc ^= byte;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ ((crc & 1) ? 0x82f63b78u : 0u);
    }
    return ~crc;
}

void check_session(uint16_t discovery, uint16_t port) {
    asl::HostConfig cfg;
    cfg.discovery_port = discovery;
    std::mutex mutex;
    asl::UdpSession session(cfg, mutex);
    asl::IncomingStreamSession req{};
    req.device_name = "mobile test";
    req.client_addr.sin_family = AF_INET;
    req.client_addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    req.client_addr.sin_port = htons(55430);
    req.session_key.resize(16);
    req.authorize = [] { std::abort(); return false; }; // Connect alone never grants access.
    uint16_t bound = 0;
    CHECK(session.start(req, bound) && bound == port);

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    CHECK(fd >= 0);
    sockaddr_in addr = req.client_addr;
    addr.sin_port = htons(53672);
    CHECK(bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    addr.sin_port = htons(port);
    auto send_packet = [&](Packet pkt) {
        if (pkt[0] & 0x80) {
            const auto crc = crc32c(pkt);
            for (int i = 0; i < 4; ++i) pkt.push_back(uint8_t(crc >> (8 * i)));
        }
        CHECK(sendto(fd, pkt.data(), pkt.size(), 0, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) ==
              ssize_t(pkt.size()));
    };
    auto receive = [&]() {
        pollfd event{fd, POLLIN, 0};
        CHECK(poll(&event, 1, 1000) == 1);
        Packet pkt(1500);
        sockaddr_in from{};
        socklen_t size = sizeof(from);
        auto n = recvfrom(fd, pkt.data(), pkt.size(), 0, reinterpret_cast<sockaddr*>(&from), &size);
        CHECK(n >= 17 && from.sin_port == addr.sin_port && (pkt[0] & 0x80));
        const auto end = size_t(n) - 4;
        uint32_t sum = 0;
        for (int i = 0; i < 4; ++i) sum |= uint32_t(pkt[end + i]) << (8 * i);
        pkt.resize(end);
        CHECK(sum == crc32c(pkt));
        return pkt;
    };

    // Pixel-style 17-byte Connect without a CRC trailer, then a retry with
    // a different timestamp. Neither the cookie nor the host clock is the echo.
    Packet connect{1, 0, 163, 0, 0, 0, 0, 0, 0, 0x98, 0x22, 0xdb, 0xbf, 0xc7, 0x3d, 0x8f, 0x3c};
    uint8_t server = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
        if (attempt) {
            connect[1] = 1;
            connect[9] = 0x12;
            connect[10] = 0x71;
        }
        send_packet(connect);
        auto ack = receive();
        CHECK(ack.size() == 17 && ack[0] == 0x82 && ack[3] == 163 && ack[4] == 0);
        CHECK(std::equal(ack.begin() + 13, ack.end(), connect.begin() + 9));
        if (attempt) CHECK(ack[2] == server);
        server = ack[2];
    }

    // Accept the ACK as the client would and start reliable control with CRC.
    send_packet({0x85, 0, 163, server, 1, 0, 0, 0, 0, 1, 2, 3, 4, 6, 0x0a, 0});
    const auto ack = receive();
    CHECK(ack.size() == 17 && ack[0] == 0x87 && ack[4] == 1);
    const auto hello = receive();
    CHECK(hello.size() > 13 && hello[0] == 0x85 && hello[2] == server && hello[3] == 163 &&
          hello[4] == 1 && hello[13] == k_EStreamControlServerHandshake);
    session.disconnect();
    session.stop();
    const auto goodbye = receive();
    CHECK(goodbye[0] == 0x89 && goodbye[4] == 0 && goodbye.size() == 13);
    CHECK(session.status() == asl::UdpSession::Status::Ready);
    close(fd);
}
} // namespace

int main() {
    check_session(27036, 27031);
    check_session(27047, 27048);
}
