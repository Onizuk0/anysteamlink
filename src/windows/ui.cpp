#include "ui/host_ui.hpp"
#include <filesystem>
#include <commdlg.h>
#include <shellapi.h>
#include <iphlpapi.h>
#include <sstream>

namespace asl {
namespace {
std::string utf8(const wchar_t* value) {
    const auto bytes=std::filesystem::path(value).u8string();
    return {bytes.begin(),bytes.end()};
}
}

void HostUI::open_url(const std::string& url) {
    if (url.empty()) return;
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void HostUI::browse_image() {
    wchar_t path[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize=sizeof(dialog);
    dialog.lpstrFilter=L"PNG\0*.png\0";
    dialog.lpstrFile=path;
    dialog.nMaxFile=std::size(path);
    dialog.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if (GetOpenFileNameW(&dialog)) draft_.image=utf8(path);
}

bool HostUI::launch_command(const AppEntry& profile,const std::string& command) {
    if (command.empty()) return true;
    const auto directory=std::filesystem::u8path(profile.workdir);
    const auto dir=directory.empty()?nullptr:directory.c_str();
    if (command=="steam://open/bigpicture") {
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",L"steam://open/bigpicture",nullptr,dir,SW_SHOW))>32)
            return true;
    } else {
        auto line=std::filesystem::u8path(command).wstring();
        STARTUPINFOW startup{};
        startup.cb=sizeof(startup);
        PROCESS_INFORMATION process{};
        if (CreateProcessW(nullptr,line.data(),nullptr,nullptr,FALSE,0,nullptr,dir,&startup,&process)) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            return true;
        }
    }
    banner_=label("Could not run profile command","Не удалось выполнить команду профиля");
    return false;
}

HostUI::SystemInfo HostUI::read_system_info() {
    SystemInfo info;
    info.os="Windows x64";
    wchar_t cpu[256]{};
    DWORD size=sizeof(cpu);
    if (RegGetValueW(HKEY_LOCAL_MACHINE,L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                    L"ProcessorNameString",RRF_RT_REG_SZ,nullptr,cpu,&size)==ERROR_SUCCESS) info.cpu=utf8(cpu);
    MEMORYSTATUSEX memory{};
    memory.dwLength=sizeof(memory);
    if (GlobalMemoryStatusEx(&memory)) info.ram=std::to_string((memory.ullTotalPhys+(1ull<<29))>>30)+" GiB";
    DISPLAY_DEVICEW gpu{};
    gpu.cb=sizeof(gpu);
    if (EnumDisplayDevicesW(nullptr,0,&gpu,0)) info.gpu=utf8(gpu.DeviceString);
    ULONG bytes=0;
    if (GetAdaptersInfo(nullptr,&bytes)==ERROR_BUFFER_OVERFLOW) {
        std::vector<unsigned char> buffer(bytes);
        auto* adapters=reinterpret_cast<IP_ADAPTER_INFO*>(buffer.data());
        if (GetAdaptersInfo(adapters,&bytes)==ERROR_SUCCESS) {
            for (auto* it=adapters;it;it=it->Next) {
                const std::string ip=it->IpAddressList.IpAddress.String;
                if (ip=="0.0.0.0" || ip.starts_with("127.")) continue;
                info.ip=ip;
                if (std::string_view(it->GatewayList.IpAddress.String)!="0.0.0.0") break;
            }
        }
    }
    return info;
}

void HostUI::enable_steam_search() {
    if (steam_auth_.valid() || disc_.steam_search_starting()) return;
    banner_.clear();
    steam_auth_ = std::async(std::launch::async, []() -> std::pair<std::unique_ptr<DiscoveryProcess>, int> {
        wchar_t self_buf[32768]{};
        if (!GetModuleFileNameW(nullptr, self_buf, 32768)) return {nullptr, -1};
        const auto svc_exe = (std::filesystem::path(self_buf).parent_path() / L"asl-discovery-svc.exe").wstring();
        SHELLEXECUTEINFOW sei{};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"runas";
        sei.lpFile = svc_exe.c_str();
        sei.lpParameters = L"--install";
        sei.nShow = SW_HIDE;
        if (!ShellExecuteExW(&sei) || !sei.hProcess) return {nullptr, -1};
        WaitForSingleObject(sei.hProcess, 30000);
        DWORD exit_code = 1;
        GetExitCodeProcess(sei.hProcess, &exit_code);
        CloseHandle(sei.hProcess);
        return {nullptr, exit_code == 0 ? 0 : -1};
    });
}
}
