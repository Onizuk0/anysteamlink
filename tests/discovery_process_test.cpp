#include "protocol/discovery_process.hpp"
#include "protocol/search_probe.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <spawn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#define CHECK(expr)                                                                                               \
    do {                                                                                                          \
        if (!(expr)) {                                                                                            \
            std::fprintf(stderr, "Failed at %d: %s\n", __LINE__, #expr);                                          \
            std::abort();                                                                                         \
        }                                                                                                         \
    } while (false)

namespace {
std::string fixture;
bool denied = false;
int launches = 0;
} // namespace
extern "C" ssize_t __wrap_getxattr(const char*, const char* name, void*, size_t) {
    CHECK(!std::strcmp(name, "security.capability"));
    errno = ENODATA;
    return -1;
}
extern "C" int __real_posix_spawn(pid_t*, const char*, const posix_spawn_file_actions_t*, const posix_spawnattr_t*,
                                  char* const*, char* const*);

// Check service settings and substitute an unprivileged child. Never contact systemd.
extern "C" int __wrap_posix_spawn(pid_t* pid, const char* path, const posix_spawn_file_actions_t* actions,
                                  const posix_spawnattr_t* attr, char* const* argv, char* const* env) {
    ++launches;
    CHECK(!std::strcmp(path, "/usr/bin/systemd-run"));
    std::vector<std::string> args;
    for (int i = 0; argv[i]; ++i)
        args.emplace_back(argv[i]);
    auto has = [&](const std::string& arg) { return std::find(args.begin(), args.end(), arg) != args.end(); };
    CHECK(has("--pipe") && has("--quiet") && has("--collect") && has("--wait"));
    CHECK(has("--uid=" + std::to_string(getuid())) && has("--gid=" + std::to_string(getgid())));
    CHECK(has("--property=CapabilityBoundingSet=CAP_NET_RAW"));
    CHECK(has("--property=AmbientCapabilities=CAP_NET_RAW"));
    CHECK(has("--property=NoNewPrivileges=yes"));
    CHECK(args[args.size() - 2] == "--");
    CHECK(args.back() == std::filesystem::read_symlink("/proc/self/exe").parent_path() / "asl-discovery");
    std::string executable = denied ? "/bin/false" : fixture;
    char* mock_argv[] = {executable.data(), nullptr};
    return __real_posix_spawn(pid, executable.c_str(), actions, attr, mock_argv, env);
}
int main(int argc, char** argv) {
    CHECK(argc == 2);
    fixture = argv[1];
    CHECK(asl::DiscoveryProcess::companion_path().empty());
    CHECK(launches == 0);
    asl::DiscoveryProcess process;
    if (getuid() == 0) {
        CHECK(process.start_for_session() < 0 && launches == 0);
        return 0;
    }
    denied = true;
    CHECK(process.start_for_session() < 0 && launches == 1);
    denied = false;
    int fd = process.start_for_session();
    CHECK(fd >= 0 && launches == 2);
    asl::SearchEndpoint endpoint{};
    CHECK(read(fd, &endpoint, sizeof(endpoint)) == sizeof(endpoint));
    CHECK(!endpoint.ip && !endpoint.port && !endpoint.reserved);
    CHECK(read(fd, &endpoint, sizeof(endpoint)) == sizeof(endpoint));
    CHECK(endpoint.ip == htonl(INADDR_LOOPBACK) && endpoint.port == htons(50000));
    process.stop();
    CHECK(waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD);
}
