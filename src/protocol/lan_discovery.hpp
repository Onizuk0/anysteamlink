#pragma once
#include <cstdint>
#include <netinet/in.h>
#include <vector>

namespace asl {
constexpr uint16_t steam_port = 27036;

// Steam's wildcard socket must retain every unicast request. Only subscribe
// to broadcast destinations, and only if an existing listener permits it.
class BroadcastListeners {
  public:
    BroadcastListeners() = default;
    BroadcastListeners(const BroadcastListeners&) = delete;
    BroadcastListeners& operator=(const BroadcastListeners&) = delete;
    ~BroadcastListeners();
    // Zero means the port is free. A nonzero value is the bind/socket error.
    int last_error() const { return last_error_; }
    void update(const std::vector<sockaddr_in>& destinations);
    struct Listener {
        in_addr_t address;
        int fd;
    };
    const std::vector<Listener>& sockets() const { return listeners_; }

  private:
    int last_error_ = 0;
    std::vector<Listener> listeners_;
};

std::vector<sockaddr_in> broadcast_destinations();
} // namespace asl
