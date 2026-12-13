// Linux test transport. Real packet serialization, poll/select and worker threads,
// no networking, desktop capture, SDL windows or input injection.
#include <arpa/inet.h>
#include <unistd.h>
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <vector>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#include "network_faults.hpp"
#include "protocol/search_probe.hpp"
extern "C" {
#include "protobuf/discovery.pb-c.h"
#include "protobuf/remoteplay.pb-c.h"
}
NetworkFaults network;
std::atomic<bool> drop_handshake{}, drop_negotiation{};
namespace {
struct Packet {
    uint16_t port;
    std::vector<char> bytes;
    bool delayed = false;
};
struct Channel {
    int writer;
    uint16_t port;
    std::deque<Packet> queue;
    in_addr_t address = INADDR_ANY;
    bool reuse = false;
};
std::map<int, Channel> bus;
std::mutex lockbus;
int video_count, audio_count;
std::map<int, std::vector<char>> dropped;
std::vector<char> held;

bool inject(bool host, const char* data, size_t len) {
    if (len < 18 || network.mode == Fault::None)
        return false;
    const auto mode = network.mode;
    const int type = data[0] & 127, ch = data[4];
    if (!host) {
        if ((type == 10 && ch == (mode == Fault::AudioDrop ? 3 : 4)) ||
            (type == 8 && ch == 1 && mode == Fault::Control))
            ++network.nacks;
        if (type == 3 && ch == 4 && data[13] == 2)
            ++network.lost;
        return false;
    }
    const auto id = uint8_t(data[7]) | uint8_t(data[8]) << 8 | ch << 16;
    if (data[1]) {
        auto it = dropped.find(id);
        if (it == dropped.end())
            return false;
        // Original fragmentation and wire data must survive, including encrypted control sequence.
        const auto& original = it->second;
        if (original.size() != len || !std::equal(data + 4, data + 9, original.begin() + 4) ||
            !std::equal(data + 13, data + len - 4, original.begin() + 13))
            std::abort();
        ++network.retransmitted;
        return mode == Fault::Permanent;
    }
    if (type == 3 && ch == 4)
        ++video_count;
    if (type == 3 && ch == 3)
        ++audio_count;
    if (type == 11 && ch == 4)
        ++network.fec_packets;
    const bool fragment = ch == 4 && type == 4 && video_count >= 6;
    if (mode == Fault::Reorder && fragment && !network.reordered && held.empty()) {
        held.assign(data, data + len);
        return true;
    }
    if ((fragment &&
         (mode == Fault::VideoDrop || mode == Fault::Pressure || mode == Fault::Permanent ||
          mode == Fault::Burst) &&
         network.dropped < (mode == Fault::Burst ? 3 : 1)) ||
        (mode == Fault::AudioDrop && type == 3 && ch == 3 && audio_count == 7) ||
        (mode == Fault::Fec && type == 11 && ch == 4 && (id & 65535) == 6 && !data[5] && !data[6]) ||
        (mode == Fault::Control && type == 5 && ch == 1 && data[13] == 69)) {
        dropped[id].assign(data, data + len);
        ++network.dropped;
        return true;
    }
    return false;
}
} // namespace

extern "C" {
int __wrap_socket(int family, int type, int) {
    if (family != AF_INET || (type & ~SOCK_CLOEXEC) != SOCK_DGRAM)
        return -1;
    std::lock_guard lock(lockbus);
    int fds[2];
    if (pipe(fds))
        return -1;
    bus[fds[0]] = {fds[1], 0, {}};
    return fds[0];
}

int __real_close(int);
int __wrap_close(int fd) {
    std::lock_guard lock(lockbus);
    auto channel = bus.find(fd);
    if (channel != bus.end()) {
        __real_close(channel->second.writer);
        bus.erase(channel);
    }
    return __real_close(fd);
}

int __wrap_bind(int fd, const sockaddr* a, socklen_t) {
    std::lock_guard lock(lockbus);
    static uint16_t next = 50000;
    const auto& addr = *reinterpret_cast<const sockaddr_in*>(a);
    auto port = addr.sin_port ? addr.sin_port : htons(next++);
    auto& self = bus.at(fd);
    self.address = addr.sin_addr.s_addr;
    if (port == htons(27036) && self.address == INADDR_ANY && network.share_steam)
        self.reuse = true;
    for (auto& [_, channel] : bus) {
        if (channel.port != port || (channel.address && self.address && channel.address != self.address))
            continue;
        if (self.reuse && channel.reuse)
            continue;
        errno = EADDRINUSE;
        return -1;
    }
    self.port = port;
    return 0;
}

int __wrap_setsockopt(int fd, int level, int opt, const void* value, socklen_t len) {
    std::lock_guard lock(lockbus);
    if (level == SOL_SOCKET && opt == SO_REUSEADDR)
        bus.at(fd).reuse = *static_cast<const int*>(value);
    if (bus.at(fd).port == htons(27048) && len == sizeof(int)) {
        if (level == IPPROTO_IP && opt == IP_TOS)
            network.tos = *static_cast<const int*>(value);
        if (level == SOL_SOCKET && opt == SO_PRIORITY)
            network.priority = *static_cast<const int*>(value);
        if (network.mode == Fault::Pressure) {
            errno = EPERM;
            return -1;
        }
    }
    return 0;
}

ssize_t __wrap_sendto(int fd, const void* p, size_t len, int flags, const sockaddr* a, socklen_t) {
    std::lock_guard lock(lockbus);
    const auto& endpoint = *reinterpret_cast<const sockaddr_in*>(a);
    std::vector<char> altered;
    if ((endpoint.sin_port == htons(27047) || bus.at(fd).port == htons(27047)) && len >= 16) {
        const auto* data = static_cast<const uint8_t*>(p);
        const unsigned size = unsigned(data[8]) | unsigned(data[9]) << 8 |
                              unsigned(data[10]) << 16 | unsigned(data[11]) << 24;
        if (size > len - 16) std::abort();
        auto* header = cmsg_remote_client_broadcast_header__unpack(nullptr, size, data + 12);
        if (!header) std::abort();
        const auto type = header->msg_type;
        cmsg_remote_client_broadcast_header__free_unpacked(header, nullptr);
        if (type == k_ERemoteDeviceStreamingResponse) {
            auto* grant = cmsg_remote_device_streaming_response__unpack(nullptr, len - size - 16, data + size + 16);
            if (!grant) std::abort();
            network.result = grant->result;
            network.encrypted_bytes = grant->encrypted_session_key.len;
            cmsg_remote_device_streaming_response__free_unpacked(grant, nullptr);
            ++network.replies;
        }
        if (type == k_ERemoteDeviceProofRequest) {
            ++network.proof_requests;
            if (network.ignore_proof) return len;
        }
        if (type == k_ERemoteDeviceProofResponse) {
            ++network.proof_responses;
            if (network.corrupt_proof) {
                // Alter the encrypted response while keeping a well-formed protobuf.
                altered.assign(data, data + len);
                if (len < size + 19 || data[size + 16] != 10) std::abort();
                altered[size + 18] ^= 1;
                p = altered.data();
            }
        }
    }
    const bool broadcast = endpoint.sin_addr.s_addr == INADDR_BROADCAST;
    if (broadcast) {
        // These tests model a client which ONLY broadcasts to 27036.
        if (!network.standard_only || endpoint.sin_port != htons(27036) || ntohs(bus.at(fd).port) < 50000)
            return len;
        if (network.search_writer >= 0) {
            // Pass the actual ihslib probe through the optional helper parser.
            std::vector<uint8_t> packet(28 + len);
            packet[0] = 0x45;
            packet[9] = 17;
            auto store = [&](int i, uint16_t v) { std::memcpy(packet.data() + i, &v, 2); };
            store(2, htons(packet.size()));
            packet[12] = 192;
            packet[13] = 168;
            packet[14] = 1;
            packet[15] = 15;
            std::fill_n(packet.begin() + 16, 4, 255);
            store(20, bus.at(fd).port);
            store(22, endpoint.sin_port);
            store(24, htons(len + 8));
            std::memcpy(packet.data() + 28, p, len);
            asl::SearchEndpoint source{};
            if (!asl::parse_search(packet, source))
                std::abort();
            source.ip = htonl(INADDR_LOOPBACK);
            if (write(network.search_writer, &source, sizeof(source)) != sizeof(source))
                std::abort();
        }
    } else if (endpoint.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) {
        return len;
    }
    for (auto& [_, dst] : bus) {
        if (dst.port != endpoint.sin_port || (dst.address && dst.address != endpoint.sin_addr.s_addr))
            continue;
        auto* data = static_cast<const char*>(p);
        const bool host = bus.at(fd).port == htons(27048) || bus.at(fd).port == htons(27031);
        if (host && len > 13 && (data[0] & 127) == 5 && data[4] == 1) {
            if (data[13] == k_EStreamControlAuthenticationResponse && len >= 18) {
                auto* auth = cauthentication_response_msg__unpack(nullptr, len - 18,
                    reinterpret_cast<const uint8_t*>(data + 14));
                if (!auth) std::abort();
                network.auth_version = auth->has_version ? int(auth->version) : 0;
                cauthentication_response_msg__free_unpacked(auth, nullptr);
            }
            if (data[13] == 7 && drop_handshake.exchange(false))
                return len;
            if (data[13] == 3 && drop_negotiation.exchange(false))
                return len;
        }
        if (inject(host, data, len)) {
            if (network.mode == Fault::Pressure) {
                if (!(flags & MSG_DONTWAIT))
                    std::abort();
                errno = ENOBUFS;
                return -1;
            }
            return len;
        }
        bool wake = dst.queue.empty();
        dst.queue.push_back({bus.at(fd).port, {data, data + len}});
        if (!held.empty() && host && len > 13 && data[4] == 4) {
            dst.queue.push_back({bus.at(fd).port, std::move(held), true});
            held.clear();
            ++network.reordered;
        }
        if (wake && write(dst.writer, "x", 1) != 1)
            return -1;
        if (!broadcast)
            break;
    }
    return len;
}

ssize_t __wrap_recvfrom(int fd, void* p, size_t len, int, sockaddr* a, socklen_t* n) {
    std::unique_lock lock(lockbus);
    auto& q = bus.at(fd).queue;
    if (q.empty())
        return -1;
    auto& msg = q.front();
    sockaddr_in s{};
    s.sin_family = AF_INET;
    s.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    s.sin_port = msg.port;
    memcpy(a, &s, sizeof s);
    *n = sizeof s;
    len = std::min(len, msg.bytes.size());
    memcpy(p, msg.bytes.data(), len);
    const bool delayed = msg.delayed;
    q.pop_front();
    char c;
    if (q.empty() && read(fd, &c, 1) != 1)
        return -1;
    lock.unlock();
    if (delayed)
        usleep(3000);
    return len;
}
}
