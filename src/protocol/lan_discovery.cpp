#include "protocol/lan_discovery.hpp"
#include <algorithm>
#include <cerrno>
#include <ifaddrs.h>
#include <net/if.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>

namespace asl {
std::vector<sockaddr_in> broadcast_destinations() {
    // SwitchLink emits both limited and subnet-directed broadcasts.
    sockaddr_in limited{};
    limited.sin_family = AF_INET;
    limited.sin_addr.s_addr = INADDR_BROADCAST;
    limited.sin_port = htons(steam_port);
    std::vector<sockaddr_in> result{limited};
    ifaddrs* interfaces = nullptr;
    if (getifaddrs(&interfaces) != 0)
        return result;
    for (auto* it = interfaces; it; it = it->ifa_next) {
        if (!(it->ifa_flags & IFF_UP) || !(it->ifa_flags & IFF_BROADCAST) ||
            (it->ifa_flags & (IFF_LOOPBACK | IFF_POINTOPOINT)) || !it->ifa_addr ||
            it->ifa_addr->sa_family != AF_INET || !it->ifa_broadaddr || it->ifa_broadaddr->sa_family != AF_INET)
            continue;
        auto addr = *reinterpret_cast<const sockaddr_in*>(it->ifa_broadaddr);
        auto ip = addr.sin_addr.s_addr;
        if (!ip || ip == reinterpret_cast<const sockaddr_in*>(it->ifa_addr)->sin_addr.s_addr ||
            std::any_of(result.begin(), result.end(), [ip](const auto& a) { return a.sin_addr.s_addr == ip; }))
            continue;
        addr.sin_port = htons(steam_port);
        result.push_back(addr);
    }
    freeifaddrs(interfaces);
    return result;
}

namespace {
int subscribe(const sockaddr_in& dest, int& error) {
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        error = errno;
        return -1;
    }
    const auto* sa = reinterpret_cast<const sockaddr*>(&dest);
    // If the address is free, give it back immediately. Do not reserve
    // 27036 ahead of Steam. Never use INADDR_ANY or SO_REUSEPORT here.
    int yes = 1;
    if (fd >= FD_SETSIZE) {
        error = EMFILE;
    } else if (bind(fd, sa, sizeof(dest)) == 0) {
        // Free, leave it available even if Steam starts later.
    } else if (errno != EADDRINUSE || setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) != 0 ||
               bind(fd, sa, sizeof(dest)) != 0) {
        error = errno;
    } else {
        return fd;
    }
    close(fd);
    return -1;
}
} // namespace

BroadcastListeners::~BroadcastListeners() {
    for (auto s : listeners_)
        close(s.fd);
}

void BroadcastListeners::update(const std::vector<sockaddr_in>& destinations) {
    last_error_ = 0;
    std::erase_if(listeners_, [&](const auto& s) {
        if (std::any_of(destinations.begin(), destinations.end(),
                        [&](const auto& a) { return a.sin_addr.s_addr == s.address; }))
            return false;
        close(s.fd);
        return true;
    });
    for (const auto& dest : destinations) {
        auto ip = dest.sin_addr.s_addr;
        if (!ip ||
            std::any_of(listeners_.begin(), listeners_.end(), [ip](const auto& s) { return s.address == ip; }))
            continue;
        int fd = subscribe(dest, last_error_);
        if (fd >= 0)
            listeners_.push_back({ip, fd});
    }
}
} // namespace asl
