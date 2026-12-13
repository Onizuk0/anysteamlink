#include "ui/system_tray.hpp"
#include <windows.h>
#include <shellapi.h>
#include <deque>
#include <string>

namespace asl {
namespace {

constexpr UINT kTrayCallbackMsg = WM_APP + 101;
constexpr UINT kTrayIconId = 1;
constexpr UINT kCmdOpen = 1001;
constexpr UINT kCmdDisconnect = 1002;
constexpr UINT kCmdQuit = 1003;
constexpr wchar_t kTrayWndClass[] = L"AnySteamLinkTrayWindow";

std::wstring utf8_to_wide(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

} // namespace

struct SystemTray::Impl {
    HWND hwnd = nullptr;
    HICON icon = nullptr;
    UINT taskbar_created_msg = 0;
    bool added = false;
    TrayLabels labels{"AnySteamLink", "Open AnySteamLink", "Disconnect stream", "Quit"};
    bool streaming = false;
    std::deque<TrayAction> actions;

    void fill_nid(NOTIFYICONDATAW& nid) const {
        nid = {};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
        nid.uCallbackMessage = kTrayCallbackMsg;
        nid.hIcon = icon;
        const std::wstring tip = utf8_to_wide(labels.tooltip.empty() ? "AnySteamLink" : labels.tooltip);
        wcsncpy_s(nid.szTip, tip.c_str(), _TRUNCATE);
    }

    bool add_icon() {
        if (!hwnd || !icon) return false;
        NOTIFYICONDATAW nid{};
        fill_nid(nid);
        added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
        return added;
    }

    void update_tip() {
        if (!added || !hwnd) return;
        NOTIFYICONDATAW nid{};
        fill_nid(nid);
        nid.uFlags = NIF_TIP;
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    void remove_icon() {
        if (!added || !hwnd) return;
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        added = false;
    }

    void show_context_menu() {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;

        const std::wstring open_w = utf8_to_wide(labels.open);
        const std::wstring disc_w = utf8_to_wide(labels.disconnect);
        const std::wstring quit_w = utf8_to_wide(labels.quit);

        AppendMenuW(menu, MF_STRING, kCmdOpen, open_w.c_str());
        SetMenuDefaultItem(menu, kCmdOpen, FALSE);
        AppendMenuW(menu, MF_STRING | (streaming ? MF_ENABLED : MF_GRAYED), kCmdDisconnect, disc_w.c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kCmdQuit, quit_w.c_str());

        POINT pt{};
        GetCursorPos(&pt);
        SetForegroundWindow(hwnd);
        const UINT cmd = TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_RETURNCMD,
                                          pt.x, pt.y, hwnd, nullptr);
        PostMessageW(hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);

        if (cmd == kCmdOpen) actions.push_back(TrayAction::Open);
        else if (cmd == kCmdDisconnect && streaming) actions.push_back(TrayAction::Disconnect);
        else if (cmd == kCmdQuit) actions.push_back(TrayAction::Quit);
    }

    static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        if (self) {
            if (msg == kTrayCallbackMsg) {
                const UINT ev = LOWORD(lp);
                if (ev == WM_LBUTTONUP || ev == WM_LBUTTONDBLCLK) {
                    self->actions.push_back(TrayAction::Open);
                } else if (ev == WM_RBUTTONUP || ev == WM_CONTEXTMENU) {
                    self->show_context_menu();
                }
                return 0;
            }
            if (self->taskbar_created_msg && msg == self->taskbar_created_msg) {
                self->added = false;
                self->add_icon();
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
};

SystemTray::SystemTray() = default;
SystemTray::~SystemTray() { shutdown(); }

bool SystemTray::init(const std::string& /*icon_png_path*/) {
    shutdown();
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = Impl::wnd_proc;
    wc.hInstance = hinst;
    wc.lpszClassName = kTrayWndClass;
    RegisterClassExW(&wc);

    auto impl = std::make_unique<Impl>();
    impl->taskbar_created_msg = RegisterWindowMessageW(L"TaskbarCreated");
    impl->hwnd = CreateWindowExW(0, kTrayWndClass, L"AnySteamLink", WS_OVERLAPPED,
                                 0, 0, 0, 0, nullptr, nullptr, hinst, impl.get());
    if (!impl->hwnd) return false;

    impl->icon = static_cast<HICON>(LoadImageW(hinst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                               GetSystemMetrics(SM_CXSMICON),
                                               GetSystemMetrics(SM_CYSMICON), LR_SHARED));
    if (!impl->icon)
        impl->icon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));

    if (!impl->add_icon()) {
        DestroyWindow(impl->hwnd);
        return false;
    }
    impl_ = std::move(impl);
    return true;
}

void SystemTray::shutdown() {
    if (!impl_) return;
    impl_->remove_icon();
    if (impl_->hwnd) {
        DestroyWindow(impl_->hwnd);
        impl_->hwnd = nullptr;
    }
    impl_.reset();
}

bool SystemTray::available() const {
    return impl_ && impl_->added;
}

void SystemTray::update(const TrayLabels& labels, bool streaming) {
    if (!impl_) return;
    const bool tip_changed = impl_->labels.tooltip != labels.tooltip;
    impl_->labels = labels;
    impl_->streaming = streaming;
    if (tip_changed) impl_->update_tip();
}

TrayAction SystemTray::poll() {
    if (!impl_ || !impl_->hwnd) return TrayAction::None;
    MSG msg{};
    while (PeekMessageW(&msg, impl_->hwnd, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (impl_->actions.empty()) return TrayAction::None;
    const TrayAction act = impl_->actions.front();
    impl_->actions.pop_front();
    return act;
}

} // namespace asl
