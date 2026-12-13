#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <zstd.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr char kMagic[8] = {'A', 'S', 'L', 'S', 'E', 'T', 'U', 'P'};
constexpr wchar_t kVersion[] = L"0.2.0-beta.1";

enum : int {
    IDC_PATH_EDIT = 101,
    IDC_BROWSE_BTN = 102,
    IDC_CHK_DESKTOP = 103,
    IDC_CHK_STARTMENU = 104,
    IDC_CHK_SERVICE = 105,
    IDC_CHK_LAUNCH = 106,
    IDC_PROGRESS = 107,
    IDC_STATUS = 108,
    IDC_INSTALL_BTN = 109,
    IDC_CANCEL_BTN = 110,
};

constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_DONE = WM_APP + 2;

struct InstallOptions {
    std::wstring install_dir;
    bool desktop_shortcut = true;
    bool start_menu_shortcut = true;
    bool install_service = true;
    bool launch_after = true;
};

HWND g_hwnd = nullptr;
HWND g_edit_path = nullptr;
HWND g_btn_browse = nullptr;
HWND g_chk_desktop = nullptr;
HWND g_chk_startmenu = nullptr;
HWND g_chk_service = nullptr;
HWND g_chk_launch = nullptr;
HWND g_progress = nullptr;
HWND g_status = nullptr;
HWND g_btn_install = nullptr;
HWND g_btn_cancel = nullptr;
HFONT g_font_title = nullptr;
HFONT g_font_sub = nullptr;
HFONT g_font_body = nullptr;
HICON g_icon_large = nullptr;
bool g_installing = false;
bool g_finished = false;
std::wstring g_installed_exe;
std::wstring g_error_msg;

int scale_dpi(int px, int dpi) {
    return MulDiv(px, dpi, 96);
}

std::wstring default_install_dir() {
    wchar_t pf[MAX_PATH]{};
    if (GetEnvironmentVariableW(L"ProgramW6432", pf, MAX_PATH) > 0 && pf[0])
        return std::wstring(pf) + L"\\AnySteamLink";
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAM_FILES, nullptr, SHGFP_TYPE_CURRENT, pf)))
        return std::wstring(pf) + L"\\AnySteamLink";
    return L"C:\\Program Files\\AnySteamLink";
}

void run_hidden(const std::wstring& cmdline) {
    std::wstring cmd = cmdline;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 20000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void stop_existing_processes() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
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

    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (scm) {
        SC_HANDLE svc = OpenServiceW(scm, L"AnySteamLinkDiscovery", SERVICE_STOP | SERVICE_QUERY_STATUS);
        if (svc) {
            SERVICE_STATUS st{};
            ControlService(svc, SERVICE_CONTROL_STOP, &st);
            for (int i = 0; i < 40; ++i) {
                if (!QueryServiceStatus(svc, &st) || st.dwCurrentState == SERVICE_STOPPED)
                    break;
                Sleep(100);
            }
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
}

bool create_shortcut(const std::filesystem::path& lnk_path, const std::filesystem::path& target,
                     const std::filesystem::path& workdir, const wchar_t* desc) {
    std::error_code ec;
    std::filesystem::create_directories(lnk_path.parent_path(), ec);
    IShellLinkW* link = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW,
                                reinterpret_cast<void**>(&link))) || !link)
        return false;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(workdir.c_str());
    link->SetIconLocation(target.c_str(), 0);
    if (desc) link->SetDescription(desc);

    IPersistFile* file = nullptr;
    bool ok = false;
    if (SUCCEEDED(link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file))) && file) {
        ok = SUCCEEDED(file->Save(lnk_path.c_str(), TRUE));
        file->Release();
    }
    link->Release();
    return ok;
}

void write_uninstall_registry(const std::filesystem::path& install_dir, uint64_t total_bytes) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE,
                        L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AnySteamLink",
                        0, nullptr, 0, KEY_WRITE | KEY_WOW64_64KEY, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return;

    auto set_str = [&](const wchar_t* name, const std::wstring& val) {
        RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(val.c_str()),
                       static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
    };
    auto set_dword = [&](const wchar_t* name, DWORD val) {
        RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&val), sizeof(val));
    };

    const std::wstring exe_path = (install_dir / L"AnySteamLink.exe").wstring();
    const std::wstring uninst_cmd = L"\"" + (install_dir / L"Uninstall.exe").wstring() + L"\"";
    set_str(L"DisplayName", L"AnySteamLink");
    set_str(L"DisplayVersion", kVersion);
    set_str(L"Publisher", L"AnySteamLink");
    set_str(L"DisplayIcon", exe_path + L",0");
    set_str(L"InstallLocation", install_dir.wstring());
    set_str(L"UninstallString", uninst_cmd);
    set_str(L"QuietUninstallString", uninst_cmd + L" /S");
    set_dword(L"NoModify", 1);
    set_dword(L"NoRepair", 1);
    set_dword(L"EstimatedSize", static_cast<DWORD>(total_bytes / 1024));
    RegCloseKey(key);
}

void launch_as_desktop_user(const std::filesystem::path& exe_path) {
    const auto dir = exe_path.parent_path().wstring();
    HWND shell_wnd = GetShellWindow();
    DWORD shell_pid = 0;
    if (shell_wnd && GetWindowThreadProcessId(shell_wnd, &shell_pid) && shell_pid) {
        if (HANDLE proc = OpenProcess(PROCESS_QUERY_INFORMATION, FALSE, shell_pid)) {
            HANDLE tok = nullptr;
            if (OpenProcessToken(proc, TOKEN_DUPLICATE, &tok)) {
                HANDLE primary = nullptr;
                if (DuplicateTokenEx(tok, TOKEN_QUERY | TOKEN_ASSIGN_PRIMARY | TOKEN_DUPLICATE |
                                          TOKEN_ADJUST_DEFAULT | TOKEN_ADJUST_SESSIONID,
                                     nullptr, SecurityImpersonation, TokenPrimary, &primary)) {
                    STARTUPINFOW si{};
                    si.cb = sizeof(si);
                    PROCESS_INFORMATION pi{};
                    std::wstring cmd = L"\"" + exe_path.wstring() + L"\"";
                    if (CreateProcessWithTokenW(primary, 0, exe_path.c_str(), cmd.data(), 0,
                                                nullptr, dir.c_str(), &si, &pi)) {
                        CloseHandle(pi.hThread);
                        CloseHandle(pi.hProcess);
                        CloseHandle(primary);
                        CloseHandle(tok);
                        CloseHandle(proc);
                        return;
                    }
                    CloseHandle(primary);
                }
                CloseHandle(tok);
            }
            CloseHandle(proc);
        }
    }
    ShellExecuteW(nullptr, L"open", exe_path.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
}

struct StreamReader {
    std::ifstream in;
    uint64_t remaining_comp = 0;
    ZSTD_DStream* dstream = nullptr;
    std::vector<uint8_t> in_buf;
    std::vector<uint8_t> out_buf;
    ZSTD_inBuffer zin{nullptr, 0, 0};
    size_t out_pos = 0;
    size_t out_len = 0;

    StreamReader() : in_buf(65536), out_buf(131072) {
        dstream = ZSTD_createDStream();
        ZSTD_initDStream(dstream);
    }
    ~StreamReader() {
        if (dstream) ZSTD_freeDStream(dstream);
    }

    bool read_exact(void* dst, size_t n) {
        auto* p = static_cast<uint8_t*>(dst);
        while (n > 0) {
            if (out_pos < out_len) {
                const size_t take = (out_len - out_pos < n) ? (out_len - out_pos) : n;
                std::memcpy(p, out_buf.data() + out_pos, take);
                out_pos += take;
                p += take;
                n -= take;
                continue;
            }
            if (zin.pos == zin.size) {
                if (remaining_comp == 0) return false;
                const size_t chunk = static_cast<size_t>(
                    remaining_comp < in_buf.size() ? remaining_comp : in_buf.size());
                in.read(reinterpret_cast<char*>(in_buf.data()), static_cast<std::streamsize>(chunk));
                if (in.gcount() != static_cast<std::streamsize>(chunk)) return false;
                remaining_comp -= chunk;
                zin = {in_buf.data(), chunk, 0};
            }
            ZSTD_outBuffer zout{out_buf.data(), out_buf.size(), 0};
            const size_t rc = ZSTD_decompressStream(dstream, &zout, &zin);
            if (ZSTD_isError(rc)) return false;
            out_pos = 0;
            out_len = zout.pos;
            if (out_len == 0 && zin.pos == zin.size && remaining_comp == 0) return false;
        }
        return true;
    }
};

bool perform_install(const InstallOptions& opts, std::wstring& err_out) {
    wchar_t self_buf[32768]{};
    if (!GetModuleFileNameW(nullptr, self_buf, 32768)) {
        err_out = L"Cannot read installer path.";
        return false;
    }

    StreamReader reader;
    reader.in.open(std::filesystem::path(self_buf), std::ios::binary);
    if (!reader.in) {
        err_out = L"Cannot open installer archive.";
        return false;
    }

    reader.in.seekg(0, std::ios::end);
    const uint64_t total_len = static_cast<uint64_t>(reader.in.tellg());
    if (total_len < 24) {
        err_out = L"Corrupted installer package.";
        return false;
    }

    reader.in.seekg(static_cast<std::streamoff>(total_len - 24), std::ios::beg);
    uint64_t comp_size = 0, uncomp_size = 0;
    char magic[8]{};
    reader.in.read(reinterpret_cast<char*>(&comp_size), 8);
    reader.in.read(reinterpret_cast<char*>(&uncomp_size), 8);
    reader.in.read(magic, 8);
    if (std::memcmp(magic, kMagic, 8) != 0 || comp_size == 0 || comp_size + 24 > total_len) {
        err_out = L"Invalid installer payload signature.";
        return false;
    }

    reader.in.seekg(static_cast<std::streamoff>(total_len - 24 - comp_size), std::ios::beg);
    reader.remaining_comp = comp_size;

    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_PROGRESS, 2, 0);
    stop_existing_processes();

    const std::filesystem::path root(opts.install_dir);
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    if (ec) {
        err_out = L"Cannot create destination folder.";
        return false;
    }

    uint32_t file_count = 0;
    if (!reader.read_exact(&file_count, sizeof(file_count)) || file_count == 0 || file_count > 10000) {
        err_out = L"Corrupted file table in installer.";
        return false;
    }

    uint64_t written_total = 0;
    std::vector<uint8_t> copy_buf(131072);
    for (uint32_t i = 0; i < file_count; ++i) {
        uint16_t path_len = 0;
        if (!reader.read_exact(&path_len, sizeof(path_len)) || path_len == 0 || path_len > 2048) {
            err_out = L"Corrupted file entry.";
            return false;
        }
        std::string rel_utf8(path_len, '\0');
        if (!reader.read_exact(rel_utf8.data(), path_len)) {
            err_out = L"Unexpected end of archive.";
            return false;
        }
        uint64_t fsize = 0;
        if (!reader.read_exact(&fsize, sizeof(fsize))) {
            err_out = L"Corrupted file size.";
            return false;
        }

        const int wlen = MultiByteToWideChar(CP_UTF8, 0, rel_utf8.data(), path_len, nullptr, 0);
        std::wstring rel_w(wlen, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, rel_utf8.data(), path_len, rel_w.data(), wlen);
        std::filesystem::path rel_path(rel_w);
        if (rel_path.is_absolute() || rel_w.find(L"..") != std::wstring::npos) {
            err_out = L"Unsafe archive path.";
            return false;
        }

        const auto dst_path = root / rel_path;
        std::filesystem::create_directories(dst_path.parent_path(), ec);
        std::ofstream out(dst_path, std::ios::binary);
        if (!out) {
            err_out = L"Cannot write file: " + dst_path.wstring();
            return false;
        }

        uint64_t left = fsize;
        while (left > 0) {
            const size_t chunk = static_cast<size_t>(left < copy_buf.size() ? left : copy_buf.size());
            if (!reader.read_exact(copy_buf.data(), chunk)) {
                err_out = L"Decompression error.";
                return false;
            }
            out.write(reinterpret_cast<const char*>(copy_buf.data()), static_cast<std::streamsize>(chunk));
            if (!out) {
                err_out = L"Disk write error.";
                return false;
            }
            left -= chunk;
            written_total += chunk;
            if (g_hwnd && uncomp_size > 0) {
                const int pct = 5 + static_cast<int>((written_total * 82) / uncomp_size);
                PostMessageW(g_hwnd, WM_APP_PROGRESS, pct, 0);
            }
        }
    }

    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_PROGRESS, 90, 1);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto host_exe = root / L"AnySteamLink.exe";
    const auto uninst_exe = root / L"Uninstall.exe";
    const auto svc_exe = root / L"asl-discovery-svc.exe";

    if (opts.desktop_shortcut) {
        wchar_t desk[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, desk)) ||
            SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, SHGFP_TYPE_CURRENT, desk))) {
            create_shortcut(std::filesystem::path(desk) / L"AnySteamLink.lnk", host_exe, root,
                            L"AnySteamLink Remote Play Host");
        }
    }
    if (opts.start_menu_shortcut) {
        wchar_t progs[MAX_PATH]{};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_PROGRAMS, nullptr, SHGFP_TYPE_CURRENT, progs)) ||
            SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_PROGRAMS, nullptr, SHGFP_TYPE_CURRENT, progs))) {
            const auto folder = std::filesystem::path(progs) / L"AnySteamLink";
            create_shortcut(folder / L"AnySteamLink.lnk", host_exe, root, L"AnySteamLink Remote Play Host");
            create_shortcut(folder / L"Uninstall AnySteamLink.lnk",
                            uninst_exe, root, L"Uninstall AnySteamLink");
        }
    }
    CoUninitialize();

    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_PROGRESS, 95, 2);
    if (opts.install_service && std::filesystem::exists(svc_exe, ec)) {
        run_hidden(L"\"" + svc_exe.wstring() + L"\" --install");
    } else {
        run_hidden(L"netsh advfirewall firewall delete rule name=\"AnySteamLink Host\"");
        run_hidden(L"netsh advfirewall firewall add rule name=\"AnySteamLink Host\" "
                   L"dir=in action=allow program=\"" + host_exe.wstring() + L"\"");
    }

    write_uninstall_registry(root, uncomp_size);
    g_installed_exe = host_exe.wstring();
    if (g_hwnd) PostMessageW(g_hwnd, WM_APP_PROGRESS, 100, 3);
    return true;
}

void browse_folder(HWND owner) {
    wchar_t current[MAX_PATH]{};
    GetWindowTextW(g_edit_path, current, MAX_PATH);

    IFileDialog* dlg = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(&dlg))) && dlg) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dlg->SetTitle(L"Select Installation Folder");
        if (SUCCEEDED(dlg->Show(owner))) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && item) {
                PWSTR psz = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                    std::filesystem::path chosen(psz);
                    if (_wcsicmp(chosen.filename().c_str(), L"AnySteamLink") != 0)
                        chosen /= L"AnySteamLink";
                    SetWindowTextW(g_edit_path, chosen.c_str());
                    CoTaskMemFree(psz);
                }
                item->Release();
            }
        }
        dlg->Release();
        return;
    }

    BROWSEINFOW bi{};
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Select Installation Folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    if (PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi)) {
        wchar_t selected[MAX_PATH]{};
        if (SHGetPathFromIDListW(pidl, selected)) {
            std::filesystem::path chosen(selected);
            if (_wcsicmp(chosen.filename().c_str(), L"AnySteamLink") != 0)
                chosen /= L"AnySteamLink";
            SetWindowTextW(g_edit_path, chosen.c_str());
        }
        CoTaskMemFree(pidl);
    }
}

void start_installation() {
    if (g_installing) return;
    wchar_t buf[32768]{};
    GetWindowTextW(g_edit_path, buf, 32768);
    std::wstring dir(buf);
    while (!dir.empty() && (dir.back() == L' ' || dir.back() == L'\t')) dir.pop_back();
    if (dir.size() < 4 || dir[1] != L':') {
        MessageBoxW(g_hwnd,
                    L"Please enter a valid full installation path (for example, C:\\Program Files\\AnySteamLink).",
                    L"AnySteamLink", MB_ICONWARNING | MB_OK);
        return;
    }

    InstallOptions opts;
    opts.install_dir = dir;
    opts.desktop_shortcut = SendMessageW(g_chk_desktop, BM_GETCHECK, 0, 0) == BST_CHECKED;
    opts.start_menu_shortcut = SendMessageW(g_chk_startmenu, BM_GETCHECK, 0, 0) == BST_CHECKED;
    opts.install_service = SendMessageW(g_chk_service, BM_GETCHECK, 0, 0) == BST_CHECKED;
    opts.launch_after = SendMessageW(g_chk_launch, BM_GETCHECK, 0, 0) == BST_CHECKED;

    g_installing = true;
    EnableWindow(g_edit_path, FALSE);
    EnableWindow(g_btn_browse, FALSE);
    EnableWindow(g_chk_desktop, FALSE);
    EnableWindow(g_chk_startmenu, FALSE);
    EnableWindow(g_chk_service, FALSE);
    EnableWindow(g_btn_install, FALSE);
    EnableWindow(g_btn_cancel, FALSE);
    SetWindowTextW(g_status, L"Extracting files...");

    std::thread([opts]() {
        std::wstring err;
        bool ok = perform_install(opts, err);
        g_error_msg = std::move(err);
        PostMessageW(g_hwnd, WM_APP_DONE, ok ? 1 : 0, 0);
    }).detach();
}

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        HDC dpi_dc = GetDC(hwnd);
        int dpi = GetDeviceCaps(dpi_dc, LOGPIXELSX);
        ReleaseDC(hwnd, dpi_dc);

        RECT rc{};
        GetClientRect(hwnd, &rc);
        RECT header{0, 0, rc.right, scale_dpi(78, dpi)};
        HBRUSH hbr = CreateSolidBrush(RGB(20, 24, 33));
        FillRect(hdc, &header, hbr);
        DeleteObject(hbr);

        if (g_icon_large) {
            int ico_sz = scale_dpi(44, dpi);
            DrawIconEx(hdc, scale_dpi(20, dpi), scale_dpi(17, dpi), g_icon_large, ico_sz, ico_sz, 0, nullptr, DI_NORMAL);
        }
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(245, 247, 250));
        HGDIOBJ old_f = SelectObject(hdc, g_font_title);
        RECT t1{scale_dpi(76, dpi), scale_dpi(15, dpi), rc.right - scale_dpi(20, dpi), scale_dpi(44, dpi)};
        DrawTextW(hdc, L"AnySteamLink Setup (0.2.0-beta.1)", -1, &t1, DT_SINGLELINE | DT_NOPREFIX);

        SetTextColor(hdc, RGB(168, 178, 195));
        SelectObject(hdc, g_font_sub);
        RECT t2{scale_dpi(76, dpi), scale_dpi(44, dpi), rc.right - scale_dpi(20, dpi), scale_dpi(70, dpi)};
        DrawTextW(hdc, L"Steam Remote Play host for Windows 10 & Windows 11 (x64) - Beta",
                  -1, &t2, DT_SINGLELINE | DT_NOPREFIX);
        SelectObject(hdc, old_f);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == IDC_BROWSE_BTN) {
            browse_folder(hwnd);
        } else if (id == IDC_INSTALL_BTN) {
            if (g_finished) {
                if (SendMessageW(g_chk_launch, BM_GETCHECK, 0, 0) == BST_CHECKED && !g_installed_exe.empty())
                    launch_as_desktop_user(g_installed_exe);
                DestroyWindow(hwnd);
            } else {
                start_installation();
            }
        } else if (id == IDC_CANCEL_BTN) {
            if (!g_installing) DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_APP_PROGRESS: {
        SendMessageW(g_progress, PBM_SETPOS, wp, 0);
        if (lp == 1) SetWindowTextW(g_status, L"Creating shortcuts...");
        else if (lp == 2) SetWindowTextW(g_status, L"Configuring LAN discovery service & firewall...");
        else if (lp == 3) SetWindowTextW(g_status, L"Installation complete!");
        return 0;
    }
    case WM_APP_DONE: {
        g_installing = false;
        if (wp == 1) {
            g_finished = true;
            SendMessageW(g_progress, PBM_SETPOS, 100, 0);
            EnableWindow(g_chk_launch, TRUE);
            SetWindowTextW(g_btn_install, L"Finish");
            EnableWindow(g_btn_install, TRUE);
            SetFocus(g_btn_install);
        } else {
            EnableWindow(g_edit_path, TRUE);
            EnableWindow(g_btn_browse, TRUE);
            EnableWindow(g_chk_desktop, TRUE);
            EnableWindow(g_chk_startmenu, TRUE);
            EnableWindow(g_chk_service, TRUE);
            EnableWindow(g_chk_launch, TRUE);
            EnableWindow(g_btn_install, TRUE);
            EnableWindow(g_btn_cancel, TRUE);
            SetWindowTextW(g_status, L"Installation failed.");
            MessageBoxW(hwnd, g_error_msg.c_str(), L"AnySteamLink", MB_ICONERROR | MB_OK);
        }
        return 0;
    }
    case WM_CLOSE:
        if (!g_installing) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR cmdline, int show) {
    if (cmdline && (wcsstr(cmdline, L"/S") || wcsstr(cmdline, L"--silent"))) {
        InstallOptions opts;
        opts.install_dir = default_install_dir();
        opts.launch_after = false;
        std::wstring err;
        return perform_install(opts, err) ? 0 : 1;
    }

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    HDC screen = GetDC(nullptr);
    const int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen) ReleaseDC(nullptr, screen);
    auto S = [&](int px) { return scale_dpi(px, dpi); };

    g_font_title = CreateFontW(-S(19), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                               OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                               DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_font_sub = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_font_body = CreateFontW(-S(14), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    g_icon_large = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, S(48), S(48), 0));

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"AnySteamLinkSetupWnd";
    wc.hIcon = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    wc.hIconSm = static_cast<HICON>(LoadImageW(hInst, MAKEINTRESOURCEW(1), IMAGE_ICON, S(16), S(16), 0));
    RegisterClassExW(&wc);

    RECT wr{0, 0, S(540), S(390)};
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&wr, style, FALSE);
    const int win_w = wr.right - wr.left;
    const int win_h = wr.bottom - wr.top;
    const int pos_x = (GetSystemMetrics(SM_CXSCREEN) - win_w) / 2;
    const int pos_y = (GetSystemMetrics(SM_CYSCREEN) - win_h) / 2;

    g_hwnd = CreateWindowExW(0, wc.lpszClassName,
                             L"AnySteamLink Setup",
                             style, pos_x, pos_y, win_w, win_h, nullptr, nullptr, hInst, nullptr);
    if (!g_hwnd) return 1;

    auto set_font = [](HWND h) { SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_font_body), TRUE); };

    HWND lbl_dir = CreateWindowExW(0, L"STATIC",
                                   L"Installation folder:",
                                   WS_CHILD | WS_VISIBLE, S(22), S(94), S(496), S(20), g_hwnd, nullptr, hInst, nullptr);
    set_font(lbl_dir);

    const std::wstring def_dir = default_install_dir();
    g_edit_path = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", def_dir.c_str(),
                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                  S(22), S(118), S(392), S(28), g_hwnd,
                                  reinterpret_cast<HMENU>(IDC_PATH_EDIT), hInst, nullptr);
    set_font(g_edit_path);

    g_btn_browse = CreateWindowExW(0, L"BUTTON", L"Browse...",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   S(422), S(117), S(96), S(30), g_hwnd,
                                   reinterpret_cast<HMENU>(IDC_BROWSE_BTN), hInst, nullptr);
    set_font(g_btn_browse);

    auto make_check = [&](int y, int id, const wchar_t* text) {
        HWND h = CreateWindowExW(0, L"BUTTON", text,
                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                 S(22), S(y), S(496), S(24), g_hwnd,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        set_font(h);
        SendMessageW(h, BM_SETCHECK, BST_CHECKED, 0);
        return h;
    };

    g_chk_desktop = make_check(162, IDC_CHK_DESKTOP, L"Create a Desktop shortcut");
    g_chk_startmenu = make_check(190, IDC_CHK_STARTMENU, L"Add shortcuts to the Start Menu");
    g_chk_service = make_check(218, IDC_CHK_SERVICE, L"Install LAN discovery service (work alongside Steam)");
    g_chk_launch = make_check(246, IDC_CHK_LAUNCH, L"Launch AnySteamLink after installation");

    g_status = CreateWindowExW(0, L"STATIC",
                               L"Ready to install.",
                               WS_CHILD | WS_VISIBLE, S(22), S(284), S(496), S(20),
                               g_hwnd, reinterpret_cast<HMENU>(IDC_STATUS), hInst, nullptr);
    set_font(g_status);

    g_progress = CreateWindowExW(0, PROGRESS_CLASSW, nullptr,
                                 WS_CHILD | WS_VISIBLE | PBS_SMOOTH,
                                 S(22), S(308), S(496), S(20),
                                 g_hwnd, reinterpret_cast<HMENU>(IDC_PROGRESS), hInst, nullptr);
    SendMessageW(g_progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));

    g_btn_install = CreateWindowExW(0, L"BUTTON", L"Install",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                    S(306), S(344), S(104), S(32), g_hwnd,
                                    reinterpret_cast<HMENU>(IDC_INSTALL_BTN), hInst, nullptr);
    set_font(g_btn_install);

    g_btn_cancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                                   S(418), S(344), S(100), S(32), g_hwnd,
                                   reinterpret_cast<HMENU>(IDC_CANCEL_BTN), hInst, nullptr);
    set_font(g_btn_cancel);

    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(g_hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (g_font_title) DeleteObject(g_font_title);
    if (g_font_sub) DeleteObject(g_font_sub);
    if (g_font_body) DeleteObject(g_font_body);
    CoUninitialize();
    return 0;
}
