#include "core/config.hpp"
#include "protocol/discovery_server.hpp"
#include "protocol/discovery_process.hpp"
#include "protocol/udp_session.hpp"
#include "ui/host_ui.hpp"
#ifndef _WIN32
#include "input/linux_uinput.hpp"
#include "video/linux_capture.hpp"
#else
#include "windows/platform.hpp"
#include <shlobj.h>
#endif
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

int main(int argc, char** argv) {
#ifndef _WIN32
    const bool flatpak = std::filesystem::exists("/.flatpak-info");
    const bool standalone = (flatpak && argc == 1) || (argc == 2 && std::string(argv[1]) == "--standalone");
    const bool with_steam = argc == 2 && std::string(argv[1]) == "--with-steam";
    const bool helper = argc == 2 && std::string(argv[1]) == "--discovery-stdin";
    if (helper) {
        struct stat in{};
        if (fstat(STDIN_FILENO, &in) || !S_ISFIFO(in.st_mode) ||
            fcntl(STDIN_FILENO, F_SETFD, FD_CLOEXEC) != 0) {
            std::fprintf(stderr, "Expected: asl-discovery | anysteamlink --discovery-stdin\n");
            return 2;
        }
    }
    if (argc != 1 && !standalone && !helper && !with_steam) {
        std::fprintf(stderr, "Usage: anysteamlink [--standalone | --with-steam | --discovery-stdin]\n");
        return 2;
    }
    const char* home = std::getenv("HOME");
    const char* config_home = std::getenv("XDG_CONFIG_HOME");
    const auto config_base = config_home && std::filesystem::path(config_home).is_absolute()
        ? std::filesystem::path(config_home) : home ? std::filesystem::path(home) / ".config" : std::filesystem::path();
    const auto cfg_path = config_base.empty() ? "./anysteamlink.ini" :
        (config_base / "anysteamlink" / "anysteamlink.ini").string();

#else
    if (argc>2 || (argc==2 && std::string(argv[1])!="--standalone")) return 2;
    const bool standalone = (argc == 2 && std::string(argv[1]) == "--standalone");
    WSADATA sockets{};
    if (WSAStartup(MAKEWORD(2,2),&sockets)!=0) return 1;
    struct SocketCleanup { ~SocketCleanup(){ WSACleanup(); } } cleanup;
    SDL_SetMainReady();
    SetProcessDPIAware();
    wchar_t local[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA,nullptr,SHGFP_TYPE_CURRENT,local))) return 1;
    const auto config=(std::filesystem::path(local)/L"AnySteamLink"/L"anysteamlink.ini").u8string();
    const std::string cfg_path(config.begin(),config.end());

#endif
    asl::HostConfig cfg;
    std::mutex cfg_mtx;
    bool generated_id = false;
    const bool initialized_config = cfg.load(cfg_path, &generated_id);
    if (!initialized_config) {
        std::error_code ec;
        if (std::filesystem::exists(std::filesystem::u8path(cfg_path), ec) || ec) {
            std::fprintf(stderr, "Cannot read %s\n", cfg_path.c_str());
            return 1;
        }
#ifndef _WIN32
        if (!flatpak) cfg.apps.push_back({"steam", "Steam Big Picture", "steam -bigpicture -pipewire", "", false, "", ""});
#else
        cfg.apps.push_back({"steam","Steam Big Picture","steam://open/bigpicture","",false,"",""});
#endif
    }
    std::error_code permissions_error;
#ifndef _WIN32
    if (initialized_config) {
        // Protect legacy files without rewriting user comments or custom entries.
        std::filesystem::permissions(cfg_path, std::filesystem::perms::owner_read |
                                     std::filesystem::perms::owner_write, permissions_error);
    }
#endif
    if (permissions_error || ((!initialized_config || generated_id) && !cfg.save(cfg_path))) {
        std::fprintf(stderr, "Cannot persist host identity in %s\n", cfg_path.c_str());
        return 1;
    }
    if (standalone) cfg.discovery_port = 27036;

#ifndef _WIN32
    asl::DiscoveryProcess receiver;
    int search_pipe = helper ? STDIN_FILENO : -1;
    asl::LinuxCapture capture(cfg.portal_restore_token, cfg.use_nvfbc, cfg.allow_hdr);
#else
    int search_pipe=-1;
    asl::WindowsCapture capture(cfg.allow_hdr);
#endif
    asl::DiscoveryServer disc(cfg, cfg_mtx, cfg_path);
#ifdef _WIN32
    asl::WindowsInput input;
#else
    asl::LinuxUinput input;
#endif
    asl::UdpSession session(cfg, cfg_mtx, &capture, &input, asl::capture_monitor);
    asl::HostUI ui(cfg, cfg_mtx, cfg_path, disc, &session);

    if (!ui.init()) {
        std::fprintf(stderr, "AnySteamLink UI initialization failed: %s\n", SDL_GetError());
        return 1;
    }
    if (!ui.run_setup()) return 0;
#ifndef _WIN32
    if (with_steam && flatpak) {
        std::fprintf(stderr,"The privileged discovery helper is only available in native Linux builds.\n");
        return 2;
    }
    if (with_steam) {
        search_pipe = receiver.start_for_session();
        if (search_pipe < 0) return 1;
    }

    if (capture.init(1920, 1080, 60) && !capture.restore_token().empty() &&
        capture.restore_token() != cfg.portal_restore_token) {
        cfg.portal_restore_token = capture.restore_token();
        cfg.save(cfg_path);
    }
#else
    if (!capture.init(1920,1080,60)) return 1;
#endif
    session.set_on_disconnected([&]() {
        ui.session_ended();
        std::printf("[ASL] Session ended\n");
        std::fflush(stdout);
    });

    session.set_on_streaming([&](bool interactive) { if (interactive) ui.enter_fullscreen_launcher(); });
    session.set_on_pad([&](uint16_t buttons) { ui.pad_pressed(buttons); });
    disc.set_session_hooks([&]() { return session.is_active(); },
                           [&](uint64_t id) { session.revoke(id); },
                           [&](uint64_t id) { return session.cancel_pending(id); });
    disc.set_on_stream_request([&](const asl::IncomingStreamSession& s) -> uint16_t {
        uint16_t port = 0;
        if (!session.start(s, port)) return 0;
        return port;
    });

#ifndef _WIN32
    if (!flatpak && !standalone && search_pipe < 0) disc.set_discovery_helper(asl::DiscoveryProcess::companion_path);
#endif
    bool discovery_ready = disc.start(search_pipe);
    if (!discovery_ready && standalone && argc==1) {
        cfg.discovery_port=27047;
        discovery_ready=disc.start();
    }
    if (!discovery_ready) {
        std::fprintf(stderr, "AnySteamLink: cannot bind UDP %u. Check for another host.\n", cfg.discovery_port);
    } else {
        std::printf("AnySteamLink: broadcasting '%s' on UDP %u (marker: ASL1)\n",
                    cfg.host_name.c_str(), cfg.discovery_port);
        std::fflush(stdout);
    }

    ui.run();
    disc.stop();
    session.stop();
    capture.shutdown();
    return discovery_ready ? 0 : 1;
}
