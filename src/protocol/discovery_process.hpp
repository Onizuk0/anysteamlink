#pragma once
#include <sys/types.h>
#include <string>
#include <stop_token>
#include <vector>

namespace asl {
// The server borrows the read end while the application owns the child.
class DiscoveryProcess {
  public:
    DiscoveryProcess() = default;
    DiscoveryProcess(const DiscoveryProcess&) = delete;
    DiscoveryProcess& operator=(const DiscoveryProcess&) = delete;
#ifdef _WIN32
    ~DiscoveryProcess() = default;
#else
    ~DiscoveryProcess();
#endif
    int start(const std::string& executable);
    // The system manager authorizes one receiver at the user's request.
    int start_for_session(std::stop_token stop = {});
    void stop();
    static std::string companion_path();

  private:
    int spawn(std::vector<std::string> command);
    int read_end_ = -1;
    pid_t pid_ = -1;
};
} // namespace asl
