// Windows background service for passive Steam Link BroadcastSearch discovery on UDP 27036.
// Uses built-in Winsock SIO_RCVALL (RCVALL_IPLEVEL) so AnySteamLink works alongside Steam
// without third-party packet capture drivers and without binding UDP 27036.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "protocol/search_probe.hpp"
#include "protocol/socket.hpp"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#ifndef RCVALL_ON
#define RCVALL_ON 1
#endif
#ifndef RCVALL_IPLEVEL
#define RCVALL_IPLEVEL 3
#endif
#ifndef SIO_RCVALL
#define SIO_RCVALL _WSAIOW(IOC_VENDOR, 1)
#endif
#ifndef PIPE_REJECT_REMOTE_CLIENTS
#define PIPE_REJECT_REMOTE_CLIENTS 0x00000008
#endif

namespace {

constexpr wchar_t kServiceName[] = L"AnySteamLinkDiscovery";
constexpr wchar_t kServiceDisplay[] = L"AnySteamLink LAN Discovery";
constexpr wchar_t kServiceDesc[] =
    L"Passively detects Steam Link LAN broadcast searches on UDP 27036 so AnySteamLink works alongside Steam.";
constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\AnySteamLinkDiscovery";

SERVICE_STATUS_HANDLE g_status_handle = nullptr;
SERVICE_STATUS g_status{};
HANDLE g_stop_event = nullptr;

CRITICAL_SECTION g_clients_lock;
std::vector<HANDLE> g_clients;

struct RawListener {
    uint32_t ip = 0;
    uint32_t mask = 0;
    uint32_t broadcast = 0;
    SOCKET sock = INVALID_SOCKET;
};

struct RecentHit {
    uint32_t ip = 0;
    uint16_t port = 0;
    uint64_t tick_ms = 0;
};

void write_pipe_timeout(HANDLE pipe, const void* data, DWORD len, DWORD timeout_ms) {
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) return;
    DWORD written = 0;
    BOOL ok = WriteFile(pipe, data, len, &written, &ov);
    if (!ok && GetLastError() == ERROR_IO_PENDING) {
        if (WaitForSingleObject(ov.hEvent, timeout_ms) == WAIT_OBJECT_0) {
            ok = GetOverlappedResult(pipe, &ov, &written, FALSE);
        } else {
            CancelIoEx(pipe, &ov);
            GetOverlappedResult(pipe, &ov, &written, TRUE);
            ok = FALSE;
        }
    }
    CloseHandle(ov.hEvent);
    if (!ok || written != len) {
        DisconnectNamedPipe(pipe);
    }
}

void broadcast_endpoint(const asl::SearchEndpoint& ep) {
    EnterCriticalSection(&g_clients_lock);
    for (auto it = g_clients.begin(); it != g_clients.end();) {
        HANDLE h = *it;
        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        bool keep = false;
        if (ov.hEvent) {
            DWORD written = 0;
            BOOL ok = WriteFile(h, &ep, sizeof(ep), &written, &ov);
            if (!ok && GetLastError() == ERROR_IO_PENDING) {
                if (WaitForSingleObject(ov.hEvent, 150) == WAIT_OBJECT_0) {
                    ok = GetOverlappedResult(h, &ov, &written, FALSE);
                } else {
                    CancelIoEx(h, &ov);
                    GetOverlappedResult(h, &ov, &written, TRUE);
                    ok = FALSE;
                }
            }
            CloseHandle(ov.hEvent);
            keep = ok && written == sizeof(ep);
        }
        if (!keep) {
            DisconnectNamedPipe(h);
            CloseHandle(h);
            it = g_clients.erase(it);
        } else {
            ++it;
        }
    }
    LeaveCriticalSection(&g_clients_lock);
}

DWORD WINAPI pipe_accept_thread(LPVOID) {
    PSECURITY_DESCRIPTOR sd = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:(A;;GR;;;AU)(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &sd, nullptr)) {
        return 1;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), sd, FALSE};

    while (WaitForSingleObject(g_stop_event, 0) != WAIT_OBJECT_0) {
        HANDLE pipe = CreateNamedPipeW(
            kPipeName,
            PIPE_ACCESS_OUTBOUND | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            16, 4096, 0, 0, &sa);
        if (pipe == INVALID_HANDLE_VALUE) {
            if (WaitForSingleObject(g_stop_event, 500) == WAIT_OBJECT_0) break;
            continue;
        }

        OVERLAPPED ov{};
        ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!ov.hEvent) {
            CloseHandle(pipe);
            break;
        }

        BOOL connected = ConnectNamedPipe(pipe, &ov);
        DWORD err = connected ? ERROR_PIPE_CONNECTED : GetLastError();
        if (err == ERROR_IO_PENDING) {
            HANDLE waits[2] = {g_stop_event, ov.hEvent};
            DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (w == WAIT_OBJECT_0 + 1) {
                DWORD dummy = 0;
                if (GetOverlappedResult(pipe, &ov, &dummy, FALSE))
                    err = ERROR_PIPE_CONNECTED;
            } else {
                CancelIoEx(pipe, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(pipe, &ov, &dummy, TRUE);
            }
        }
        CloseHandle(ov.hEvent);

        if (err == ERROR_PIPE_CONNECTED && WaitForSingleObject(g_stop_event, 0) != WAIT_OBJECT_0) {
            asl::SearchEndpoint ready{};
            write_pipe_timeout(pipe, &ready, sizeof(ready), 400);
            EnterCriticalSection(&g_clients_lock);
            if (g_clients.size() >= 16) {
                DisconnectNamedPipe(g_clients.front());
                CloseHandle(g_clients.front());
                g_clients.erase(g_clients.begin());
            }
            g_clients.push_back(pipe);
            LeaveCriticalSection(&g_clients_lock);
        } else {
            CloseHandle(pipe);
        }
    }

    EnterCriticalSection(&g_clients_lock);
    for (HANDLE h : g_clients) {
        DisconnectNamedPipe(h);
        CloseHandle(h);
    }
    g_clients.clear();
    LeaveCriticalSection(&g_clients_lock);
    LocalFree(sd);
    return 0;
}

SOCKET open_raw_listener(uint32_t local_ip) {
    SOCKET s = socket(AF_INET, SOCK_RAW, IPPROTO_IP);
    if (s == INVALID_SOCKET) return INVALID_SOCKET;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = local_ip;
    addr.sin_port = 0;
    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(s);
        return INVALID_SOCKET;
    }

    DWORD mode = RCVALL_IPLEVEL;
    DWORD returned = 0;
    if (WSAIoctl(s, SIO_RCVALL, &mode, sizeof(mode), nullptr, 0, &returned, nullptr, nullptr) != 0) {
        mode = RCVALL_ON;
        if (WSAIoctl(s, SIO_RCVALL, &mode, sizeof(mode), nullptr, 0, &returned, nullptr, nullptr) != 0) {
            closesocket(s);
            return INVALID_SOCKET;
        }
    }

    u_long nonblock = 1;
    ioctlsocket(s, FIONBIO, &nonblock);
    return s;
}

void refresh_listeners(std::vector<RawListener>& listeners) {
    struct AdapterNet { uint32_t ip, mask, broadcast; };
    std::vector<AdapterNet> desired;

    ULONG bytes = 0;
    if (GetAdaptersInfo(nullptr, &bytes) == ERROR_BUFFER_OVERFLOW && bytes > 0) {
        std::vector<uint8_t> buf(bytes);
        auto* info = reinterpret_cast<IP_ADAPTER_INFO*>(buf.data());
        if (GetAdaptersInfo(info, &bytes) == ERROR_SUCCESS) {
            for (auto* it = info; it; it = it->Next) {
                for (auto* a = &it->IpAddressList; a; a = a->Next) {
                    in_addr ip{}, mask{};
                    if (inet_pton(AF_INET, a->IpAddress.String, &ip) == 1 &&
                        inet_pton(AF_INET, a->IpMask.String, &mask) == 1 &&
                        ip.s_addr != 0 && mask.s_addr != 0 &&
                        (ntohl(ip.s_addr) >> 24) != 127) {
                        uint32_t bcast = (ip.s_addr & mask.s_addr) | ~mask.s_addr;
                        if (std::none_of(desired.begin(), desired.end(),
                                         [&](const auto& x) { return x.ip == ip.s_addr; })) {
                            desired.push_back({ip.s_addr, mask.s_addr, bcast});
                        }
                    }
                }
            }
        }
    }

    for (auto it = listeners.begin(); it != listeners.end();) {
        if (std::none_of(desired.begin(), desired.end(), [&](const auto& d) { return d.ip == it->ip; })) {
            closesocket(it->sock);
            it = listeners.erase(it);
        } else {
            ++it;
        }
    }

    for (const auto& d : desired) {
        if (std::any_of(listeners.begin(), listeners.end(), [&](const auto& l) { return l.ip == d.ip; }))
            continue;
        SOCKET s = open_raw_listener(d.ip);
        if (s != INVALID_SOCKET)
            listeners.push_back({d.ip, d.mask, d.broadcast, s});
    }
}

void run_discovery_engine() {
    InitializeCriticalSection(&g_clients_lock);
    HANDLE pipe_thread = CreateThread(nullptr, 0, pipe_accept_thread, nullptr, 0, nullptr);

    std::vector<RawListener> listeners;
    std::array<RecentHit, 16> recent{};
    size_t recent_idx = 0;
    uint64_t next_refresh = 0;
    std::vector<uint8_t> buf(65536);

    while (WaitForSingleObject(g_stop_event, 0) != WAIT_OBJECT_0) {
        const uint64_t now = GetTickCount64();
        if (now >= next_refresh) {
            refresh_listeners(listeners);
            next_refresh = now + 5000;
        }
        if (listeners.empty()) {
            WaitForSingleObject(g_stop_event, 500);
            continue;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        size_t added = 0;
        for (const auto& l : listeners) {
            if (added < FD_SETSIZE) {
                FD_SET(l.sock, &rfds);
                ++added;
            }
        }
        timeval tv{0, 250000};
        if (select(0, &rfds, nullptr, nullptr, &tv) <= 0)
            continue;

        const uint64_t tick = GetTickCount64();
        for (const auto& l : listeners) {
            if (!FD_ISSET(l.sock, &rfds)) continue;
            for (int drain = 0; drain < 64; ++drain) {
                int n = recv(l.sock, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0);
                if (n <= 0) break;
                if (n < 44 || n > 2048 || buf[0] != 0x45 || buf[9] != IPPROTO_UDP)
                    continue;
                const uint16_t dst_port = (uint16_t(buf[22]) << 8) | buf[23];
                if (dst_port != asl::steam_port)
                    continue;
                uint32_t src_ip = 0, dst_ip = 0;
                std::memcpy(&src_ip, buf.data() + 12, 4);
                std::memcpy(&dst_ip, buf.data() + 16, 4);
                if (dst_ip != INADDR_BROADCAST && dst_ip != l.broadcast)
                    continue;
                if ((src_ip & l.mask) != (l.ip & l.mask) || src_ip == l.ip ||
                    src_ip == l.broadcast || src_ip == (l.ip & l.mask))
                    continue;

                asl::SearchEndpoint ep{};
                if (!asl::parse_search({buf.data(), static_cast<size_t>(n)}, ep))
                    continue;

                bool duplicate = false;
                for (const auto& r : recent) {
                    if (r.ip == ep.ip && r.port == ep.port && tick - r.tick_ms < 50) {
                        duplicate = true;
                        break;
                    }
                }
                if (duplicate) continue;
                recent[recent_idx++ % recent.size()] = {ep.ip, ep.port, tick};
                broadcast_endpoint(ep);
            }
        }
    }

    for (auto& l : listeners) closesocket(l.sock);
    if (pipe_thread) {
        CancelSynchronousIo(pipe_thread);
        WaitForSingleObject(pipe_thread, 2000);
        CloseHandle(pipe_thread);
    }
    DeleteCriticalSection(&g_clients_lock);
}

void run_hidden_cmd(const std::wstring& cmdline) {
    std::wstring mutable_cmd = cmdline;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, mutable_cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 10000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void configure_firewall(bool enable, const std::filesystem::path& exe_dir) {
    run_hidden_cmd(L"netsh advfirewall firewall delete rule name=\"AnySteamLink Discovery\"");
    run_hidden_cmd(L"netsh advfirewall firewall delete rule name=\"AnySteamLink Host\"");
    if (!enable) return;
    run_hidden_cmd(L"netsh advfirewall firewall add rule name=\"AnySteamLink Discovery\" "
                   L"dir=in action=allow protocol=UDP localport=27036");
    const auto host_exe = exe_dir / L"AnySteamLink.exe";
    std::error_code ec;
    if (std::filesystem::exists(host_exe, ec)) {
        run_hidden_cmd(L"netsh advfirewall firewall add rule name=\"AnySteamLink Host\" "
                       L"dir=in action=allow program=\"" + host_exe.wstring() + L"\"");
    }
}

void stop_service_and_wait(SC_HANDLE svc) {
    SERVICE_STATUS st{};
    ControlService(svc, SERVICE_CONTROL_STOP, &st);
    for (int i = 0; i < 50; ++i) {
        if (!QueryServiceStatus(svc, &st) || st.dwCurrentState == SERVICE_STOPPED)
            break;
        Sleep(100);
    }
}

int install_service() {
    wchar_t self_buf[32768]{};
    if (!GetModuleFileNameW(nullptr, self_buf, 32768)) return 1;
    std::filesystem::path self_path(self_buf);
    std::wstring quoted = L"\"" + self_path.wstring() + L"\"";

    configure_firewall(true, self_path.parent_path());

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) return 1;

    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_ALL_ACCESS);
    if (svc) {
        stop_service_and_wait(svc);
        ChangeServiceConfigW(svc, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                             quoted.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, kServiceDisplay);
    } else {
        svc = CreateServiceW(scm, kServiceName, kServiceDisplay, SERVICE_ALL_ACCESS,
                             SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
                             quoted.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr);
    }
    if (!svc) {
        CloseServiceHandle(scm);
        return 1;
    }

    SERVICE_DESCRIPTIONW desc{const_cast<LPWSTR>(kServiceDesc)};
    ChangeServiceConfig2W(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    BOOL started = StartServiceW(svc, 0, nullptr);
    DWORD err = started ? ERROR_SUCCESS : GetLastError();
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return (started || err == ERROR_SERVICE_ALREADY_RUNNING) ? 0 : 1;
}

int uninstall_service() {
    wchar_t self_buf[32768]{};
    GetModuleFileNameW(nullptr, self_buf, 32768);
    configure_firewall(false, std::filesystem::path(self_buf).parent_path());

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) return 1;
    SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
    if (svc) {
        stop_service_and_wait(svc);
        DeleteService(svc);
        CloseServiceHandle(svc);
    }
    CloseServiceHandle(scm);
    return 0;
}

DWORD WINAPI service_ctrl_handler(DWORD control, DWORD, LPVOID, LPVOID) {
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        g_status.dwCurrentState = SERVICE_STOP_PENDING;
        SetServiceStatus(g_status_handle, &g_status);
        if (g_stop_event) SetEvent(g_stop_event);
        return NO_ERROR;
    }
    if (control == SERVICE_CONTROL_INTERROGATE)
        return NO_ERROR;
    return ERROR_CALL_NOT_IMPLEMENTED;
}

VOID WINAPI service_main(DWORD, LPWSTR*) {
    g_status_handle = RegisterServiceCtrlHandlerExW(kServiceName, service_ctrl_handler, nullptr);
    if (!g_status_handle) return;

    g_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    g_status.dwCurrentState = SERVICE_START_PENDING;
    SetServiceStatus(g_status_handle, &g_status);

    g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);

    g_status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    g_status.dwCurrentState = SERVICE_RUNNING;
    SetServiceStatus(g_status_handle, &g_status);

    run_discovery_engine();

    WSACleanup();
    if (g_stop_event) CloseHandle(g_stop_event);
    g_status.dwControlsAccepted = 0;
    g_status.dwCurrentState = SERVICE_STOPPED;
    SetServiceStatus(g_status_handle, &g_status);
}

BOOL WINAPI console_ctrl_handler(DWORD) {
    if (g_stop_event) SetEvent(g_stop_event);
    return TRUE;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc >= 2) {
        std::wstring arg = argv[1];
        if (arg == L"--install") return install_service();
        if (arg == L"--uninstall") return uninstall_service();
        if (arg == L"--console") {
            WSADATA wsa{};
            if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return 1;
            g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
            std::printf("[ASL/DiscoverySvc] Running in console mode...\n");
            run_discovery_engine();
            CloseHandle(g_stop_event);
            WSACleanup();
            return 0;
        }
    }

    SERVICE_TABLE_ENTRYW table[] = {
        {const_cast<LPWSTR>(kServiceName), service_main},
        {nullptr, nullptr},
    };
    if (!StartServiceCtrlDispatcherW(table))
        return 1;
    return 0;
}
