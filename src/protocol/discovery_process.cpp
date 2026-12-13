#include "protocol/discovery_process.hpp"
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fcntl.h>
#include <spawn.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <sys/xattr.h>
#include <unistd.h>

namespace asl {
DiscoveryProcess::~DiscoveryProcess() {
    stop();
}

namespace {
std::string receiver_path() {
    // Never use PATH or the caller's working directory to select a helper.
    std::error_code ec;
    auto self = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec || !self.is_absolute())
        return {};
    auto path = self.parent_path() / "asl-discovery";
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(path, ec)) ||
        access(path.c_str(), X_OK) != 0) {
        std::fprintf(stderr, "[ASL/Discovery] Missing helper %s. Build the asl-discovery target.\n", path.c_str());
        return {};
    }
    return path.string();
}
} // namespace

std::string DiscoveryProcess::companion_path() {
    auto path = receiver_path();
    if (path.empty())
        return {};
    // Automatic startup is opt-in. Do not trigger authorization on a normal launch.
    if (getxattr(path.c_str(), "security.capability", nullptr, 0) <= 0) {
        const int error = errno;
        std::fprintf(stderr,
                     "[ASL/Discovery] %s: security.capability: %s. "
                     "For one session use ./anysteamlink --with-steam\n",
                     path.c_str(), std::strerror(error));
        return {};
    }
    return path;
}

int DiscoveryProcess::start_for_session(std::stop_token cancel) {
    if (cancel.stop_requested()) return -1;
    const auto path = receiver_path();
    if (path.empty())
        return -1;
    if (getuid() == 0 || getuid() != geteuid() || getgid() != getegid()) {
        std::fprintf(stderr, "[ASL/Discovery] Run --with-steam as your regular desktop user, without sudo.\n");
        return -1;
    }
    struct stat st{};
    if (stat(path.c_str(), &st) || (st.st_uid != getuid() && st.st_uid != 0) ||
        (st.st_mode & (S_IWGRP | S_IWOTH | S_ISUID | S_ISGID))) {
        std::fprintf(stderr,
                     "[ASL/Discovery] Check helper ownership and permissions (chmod 700 ./asl-discovery).\n");
        return -1;
    }
    std::fprintf(stderr,
                 "[ASL/Discovery] Requesting system authorization for this session's LAN receiver only...\n");
    // No shell, user-supplied command, permanent unit or changes to the executable.
    // --pipe preserves the receiver's binary stdout protocol.
    const int fd = spawn({"/usr/bin/systemd-run", "--quiet", "--pipe", "--wait", "--collect",
                          "--service-type=exec", "--expand-environment=no",
                          "--description=AnySteamLink LAN discovery", "--uid=" + std::to_string(getuid()),
                          "--gid=" + std::to_string(getgid()), "--property=CapabilityBoundingSet=CAP_NET_RAW",
                          "--property=AmbientCapabilities=CAP_NET_RAW", "--property=NoNewPrivileges=yes",
                          "--property=ProtectSystem=strict", "--property=ProtectHome=read-only", "--", path});
    if (fd < 0)
        return -1;

    // Authorization can take longer than the server's normal 3s startup timeout.
    // Leave the ready record in the pipe for the regular handshake validation.
    using namespace std::chrono;
    const auto deadline = steady_clock::now() + seconds(90);
    pollfd event{fd, POLLIN, 0};
    while (!cancel.stop_requested() && steady_clock::now() < deadline) {
        const int result = poll(&event, 1, 200);
        if (result == 0 || (result < 0 && errno == EINTR)) continue;
        if (result > 0 && (event.revents & POLLIN) && !(event.revents & (POLLHUP | POLLERR))) return fd;
        std::fprintf(stderr, "[ASL/Discovery] Receiver did not start. Check systemd and authorization.\n");
        break;
    }
    if (steady_clock::now() >= deadline)
        std::fprintf(stderr, "[ASL/Discovery] Timed out waiting for authorization or receiver startup.\n");
    stop();
    return -1;
}

int DiscoveryProcess::start(const std::string& executable) {
    if (executable.empty())
        return -1;
    return spawn({executable});
}

int DiscoveryProcess::spawn(std::vector<std::string> command) {
    if (pid_ > 0)
        return -1;
    std::vector<char*> argv;
    for (auto& arg : command)
        argv.push_back(arg.data());
    argv.push_back(nullptr);
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) {
        std::perror("[ASL/Discovery] pipe");
        return -1;
    }
    posix_spawn_file_actions_t actions;
    int error = posix_spawn_file_actions_init(&actions);
    if (!error) {
        if (fds[0] >= FD_SETSIZE)
            error = EMFILE;
        if (!error)
            error = posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
        if (!error)
            error = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
#ifdef __GLIBC__
        if (!error)
            error = posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#endif
        if (!error)
            error = posix_spawn(&pid_, argv[0], &actions, nullptr, argv.data(), environ);
        posix_spawn_file_actions_destroy(&actions);
    }
    close(fds[1]);
    if (error) {
        close(fds[0]);
        pid_ = -1;
        std::fprintf(stderr, "[ASL/Discovery] Cannot start %s: %s\n", argv[0], std::strerror(error));
        return -1;
    }
    read_end_ = fds[0];
    return read_end_;
}

void DiscoveryProcess::stop() {
    if (read_end_ >= 0) {
        close(read_end_);
        read_end_ = -1;
    }
    if (pid_ <= 0)
        return;
    int status = 0;
    pid_t rc;
    do {
        rc = waitpid(pid_, &status, WNOHANG);
    } while (rc < 0 && errno == EINTR);
    if (rc == 0) {
        kill(pid_, SIGTERM);
        while (waitpid(pid_, &status, 0) < 0 && errno == EINTR) {
        }
    }
    pid_ = -1;
}
} // namespace asl
