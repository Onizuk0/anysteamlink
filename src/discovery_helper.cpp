// Optional Linux companion for systems where Steam exclusively owns UDP 27036.
// It never binds a UDP port, never sends packets and never opens a game/session.
#include "protocol/search_probe.hpp"
#include "protocol/lan_discovery.hpp"
#include <cerrno>
#include <cstdio>
#include <linux/capability.h>
#include <linux/filter.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <poll.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <cstring>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace {
// The packet socket sees broadcasts before normal IP routing. Only reply
// to on-link senders on the receiving interface and its broadcast addresses.
bool local_search(int index, uint32_t ip, const uint8_t* dst) {
    ifaddrs* interfaces = nullptr;
    if (getifaddrs(&interfaces) != 0)
        return false;
    uint32_t target;
    std::memcpy(&target, dst, 4);
    bool accepted = false;
    for (auto* it = interfaces; it; it = it->ifa_next) {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !(it->ifa_flags & IFF_BROADCAST) ||
            !it->ifa_netmask || !it->ifa_broadaddr || if_nametoindex(it->ifa_name) != static_cast<unsigned>(index))
            continue;
        auto address = [](const sockaddr* a) { return reinterpret_cast<const sockaddr_in*>(a)->sin_addr.s_addr; };
        const auto local = address(it->ifa_addr), mask = address(it->ifa_netmask),
                   broadcast = address(it->ifa_broadaddr);
        if (mask && (local & mask) == (ip & mask) && ip != local && ip != broadcast && ip != (local & mask) &&
            (target == INADDR_BROADCAST || target == broadcast)) {
            accepted = true;
            break;
        }
    }
    freeifaddrs(interfaces);
    return accepted;
}

int open_search_socket() {
    // Protocol zero: no delivery until the fixed broadcast-only filter is locked.
    int fd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    __user_cap_header_struct header{_LINUX_CAPABILITY_VERSION_3, 0};
    __user_cap_data_struct empty[2]{};
    if (syscall(SYS_capset, &header, empty) != 0 || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0)
        return -1;
    // IPv4 with no options, unfragmented UDP, standard Steam broadcast magic.
    sock_filter rules[] = {BPF_STMT(BPF_LD | BPF_W | BPF_ABS, static_cast<uint32_t>(SKF_AD_OFF + SKF_AD_PKTTYPE)),
                           BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, PACKET_BROADCAST, 0, 13),
                           BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 0),
                           BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x45, 0, 11),
                           BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 9),
                           BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_UDP, 0, 9),
                           BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 6),
                           BPF_JUMP(BPF_JMP | BPF_JSET | BPF_K, 0x3fff, 7, 0),
                           BPF_STMT(BPF_LD | BPF_H | BPF_ABS, 22),
                           BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, asl::steam_port, 0, 5),
                           BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 28),
                           BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0xffffffff, 0, 3),
                           BPF_STMT(BPF_LD | BPF_W | BPF_ABS, 32),
                           BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, 0x214c5fa0, 0, 1),
                           BPF_STMT(BPF_RET | BPF_K, 2048),
                           BPF_STMT(BPF_RET | BPF_K, 0)};
    sock_fprog filter{static_cast<unsigned short>(sizeof(rules) / sizeof(*rules)), rules};
    int one = 1;
    sockaddr_ll addr{};
    addr.sll_family = AF_PACKET;
    addr.sll_protocol = htons(ETH_P_IP);
    if (setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &filter, sizeof(filter)) ||
        setsockopt(fd, SOL_SOCKET, SO_LOCK_FILTER, &one, sizeof(one)) ||
        bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)))
        return -1;
    return fd;
}
} // namespace
int main() {
    struct stat out{};
    if (geteuid() == 0 || fstat(STDOUT_FILENO, &out) || !S_ISFIFO(out.st_mode)) {
        std::fprintf(stderr, "Run as a regular user: asl-discovery | anysteamlink --discovery-stdin\n");
        return 2;
    }
    int fd = open_search_socket();
    if (fd < 0) {
        std::perror("[ASL] Broadcast helper unavailable");
        return 1;
    }
    pollfd wait[] = {{fd, POLLIN, 0}, {STDOUT_FILENO, 0, 0}};
    asl::SearchEndpoint source{};
    if (write(STDOUT_FILENO, &source, sizeof(source)) != sizeof(source))
        return 1;
    for (;;) {
        if (poll(wait, 2, -1) < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        if (wait[1].revents || !(wait[0].revents & POLLIN))
            break;
        uint8_t data[2048];
        sockaddr_ll sender{};
        socklen_t length = sizeof(sender);
        auto n = recvfrom(fd, data, sizeof(data), MSG_TRUNC, reinterpret_cast<sockaddr*>(&sender), &length);
        if (n > 0 && size_t(n) <= sizeof(data) && asl::parse_search({data, size_t(n)}, source) &&
            local_search(sender.sll_ifindex, source.ip, data + 16) &&
            write(STDOUT_FILENO, &source, sizeof(source)) != sizeof(source))
            break;
    }
    close(fd);
}
