// Test stand-in for the Linux receiver. No network access or permissions.
#include "protocol/search_probe.hpp"
#include <arpa/inet.h>
#include <unistd.h>

int main() {
    asl::SearchEndpoint hello{};
    if (write(STDOUT_FILENO, &hello, sizeof(hello)) != sizeof(hello))
        return 1;

    // The first client socket in memory_udp.cpp has this ephemeral address.
    asl::SearchEndpoint search{htonl(INADDR_LOOPBACK), htons(50000), 0};
    do {
        usleep(150000);
    } while (write(STDOUT_FILENO, &search, sizeof(search)) == sizeof(search));
}
