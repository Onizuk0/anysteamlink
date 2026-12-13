#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <filesystem>
#include <string>

namespace {

void run_hidden(const std::wstring& cmdline) {
    std::wstring cmd = cmdline;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 15000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void stop_running_host() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, L"AnySteamLink.exe") == 0) {
                if (HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID)) {
                    TerminateProcess(h, 0);
                    WaitForSingleObject(h, 3000);
                    CloseHandle(h);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

void remove_shortcuts() {
    wchar_t dir[MAX_PATH]{};
    std::error_code ec;
    for (int csidl : {CSIDL_COMMON_DESKTOPDIRECTORY, CSIDL_DESKTOPDIRECTORY}) {
        if (SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, dir)))
            std::filesystem::remove(std::filesystem::path(dir) / L"AnySteamLink.lnk", ec);
    }
    for (int csidl : {CSIDL_COMMON_PROGRAMS, CSIDL_PROGRAMS}) {
        if (SUCCEEDED(SHGetFolderPathW(nullptr, csidl, nullptr, SHGFP_TYPE_CURRENT, dir)))
            std::filesystem::remove_all(std::filesystem::path(dir) / L"AnySteamLink", ec);
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR cmdline, int) {
    const bool silent = cmdline && (wcsstr(cmdline, L"/S") || wcsstr(cmdline, L"--silent"));

    wchar_t self_buf[32768]{};
    if (!GetModuleFileNameW(nullptr, self_buf, 32768)) return 1;
    std::filesystem::path self_path(self_buf);
    std::filesystem::path install_dir = self_path.parent_path();

    // Safety check: only uninstall from a directory that actually contains AnySteamLink.exe
    std::error_code ec;
    if (!std::filesystem::exists(install_dir / L"AnySteamLink.exe", ec) &&
        !std::filesystem::exists(install_dir / L"asl-discovery-svc.exe", ec)) {
        if (!silent) {
            MessageBoxW(nullptr,
                        L"AnySteamLink installation directory not found.",
                        L"AnySteamLink", MB_ICONERROR | MB_OK);
        }
        return 1;
    }

    if (!silent) {
        int ans = MessageBoxW(
            nullptr,
            L"Uninstall AnySteamLink and its LAN discovery service from this computer?",
            L"Uninstall AnySteamLink",
            MB_ICONQUESTION | MB_YESNO);
        if (ans != IDYES) return 0;
    }

    stop_running_host();

    const auto svc_exe = install_dir / L"asl-discovery-svc.exe";
    if (std::filesystem::exists(svc_exe, ec)) {
        run_hidden(L"\"" + svc_exe.wstring() + L"\" --uninstall");
    } else {
        run_hidden(L"sc.exe stop AnySteamLinkDiscovery");
        run_hidden(L"sc.exe delete AnySteamLinkDiscovery");
        run_hidden(L"netsh advfirewall firewall delete rule name=\"AnySteamLink Discovery\"");
        run_hidden(L"netsh advfirewall firewall delete rule name=\"AnySteamLink Host\"");
    }

    remove_shortcuts();
    RegDeleteKeyExW(HKEY_LOCAL_MACHINE,
                    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AnySteamLink",
                    KEY_WOW64_64KEY, 0);

    for (const auto& entry : std::filesystem::directory_iterator(install_dir, ec)) {
        if (entry.path().filename() == self_path.filename()) continue;
        std::filesystem::remove_all(entry.path(), ec);
    }

    if (!silent) {
        MessageBoxW(nullptr,
                    L"AnySteamLink has been uninstalled.",
                    L"AnySteamLink", MB_ICONINFORMATION | MB_OK);
    }

    wchar_t comspec[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"COMSPEC", comspec, MAX_PATH))
        wcscpy_s(comspec, L"C:\\Windows\\System32\\cmd.exe");
    std::wstring cleanup_cmd = L"\"" + std::wstring(comspec) + L"\" /c ping 127.0.0.1 -n 2 >nul & del /f /q \"" +
                               self_path.wstring() + L"\" & rmdir \"" + install_dir.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cleanup_cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, L"C:\\Windows\\System32", &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return 0;
}
