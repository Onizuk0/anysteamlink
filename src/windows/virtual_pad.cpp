#include "windows/platform.hpp"
#include "windows/xbox_report.hpp"
#include <cfgmgr32.h>
#include <winioctl.h>
#include <cstdio>
#include <cwchar>
#include <vector>

namespace asl {
namespace {
// ViGEmBus version 1 device interface (ViGEmClient/include/ViGEm/km/BusShared.h).
// Only the bus driver is required. All requests belong to the receive thread.
constexpr GUID bus_id{0x96e42b22, 0xf5e9, 0x42f8, {0xb0,0x43,0xed,0x0f,0x93,0x2f,0x01,0x4f}};
constexpr DWORD control(DWORD function, DWORD access = FILE_WRITE_DATA) {
    return CTL_CODE(FILE_DEVICE_BUS_EXTENDER, function, METHOD_BUFFERED, access);
}
constexpr DWORD plug = control(0x801), unplug = control(0x802), version = control(0x803);
constexpr DWORD notify = control(0xa01, FILE_READ_DATA | FILE_WRITE_DATA), submit = control(0xa02);
struct Request { DWORD size, value; };
struct Plug { DWORD size, serial, type; WORD vid, pid; };
struct Update { DWORD size, serial; XboxReport report; };
struct Feedback { DWORD size, serial; BYTE large, small, led, reserved; };
static_assert(sizeof(Request)==8 && sizeof(Plug)==16 && sizeof(Update)==20 && sizeof(Feedback)==12);

void cancel(HANDLE bus, OVERLAPPED& io) {
    CancelIoEx(bus, &io);
    DWORD bytes;
    GetOverlappedResult(bus, &io, &bytes, TRUE); // Keep the buffers alive until completion.
}
} // namespace

struct WindowsInput::VirtualPad {
    HANDLE bus = INVALID_HANDLE_VALUE;
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    OVERLAPPED listener{};
    Feedback feedback{};
    Update update{};
    bool attempted = false, dirty = false, listening = false;
    ULONGLONG next_update = 0, next_listen = 0, refresh = 0;
    RumbleEffect motors{};

    template<class T> bool command(DWORD code, T data) {
        OVERLAPPED io{};
        io.hEvent = done;
        DWORD bytes;
        if (DeviceIoControl(bus, code, &data, sizeof(data), nullptr, 0, &bytes, &io)) return true;
        if (GetLastError() != ERROR_IO_PENDING) return false;
        if (GetOverlappedResultEx(bus, &io, &bytes, 100, FALSE)) return true;
        if (GetLastError() == WAIT_TIMEOUT) cancel(bus, io);
        return false;
    }

    bool connect() {
        attempted = true;
        GUID id = bus_id;
        ULONG count = 0;
        constexpr auto present = CM_GET_DEVICE_INTERFACE_LIST_PRESENT;
        if (!done || CM_Get_Device_Interface_List_SizeW(&count, &id, nullptr, present) != CR_SUCCESS || count < 2)
            return false;
        std::vector<wchar_t> paths(count);
        if (CM_Get_Device_Interface_ListW(&id, nullptr, paths.data(), count, present) != CR_SUCCESS) return false;
        for (auto path = paths.data(); *path; path += std::wcslen(path) + 1) {
            bus = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (bus == INVALID_HANDLE_VALUE) continue;
            if (command(version, Request{sizeof(Request), 1})) {
                for (DWORD n = 1; n <= 16; ++n) {
                    if (!command(plug, Plug{sizeof(Plug), n, 0, 0x045e, 0x028e})) continue;
                    update = {sizeof(Update), n, {}};
                    listener.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                    dirty = true;
                    return true;
                }
            }
            CloseHandle(bus);
            bus = INVALID_HANDLE_VALUE;
        }
        return false;
    }

    ~VirtualPad() {
        if (bus != INVALID_HANDLE_VALUE) {
            if (listening) cancel(bus, listener);
            update.report = {};
            command(submit, update);
            command(unplug, Request{sizeof(Request), update.serial});
            CloseHandle(bus);
        }
        if (listener.hEvent) CloseHandle(listener.hEvent);
        if (done) CloseHandle(done);
    }

    void flush(ULONGLONG now) {
        // Windows enumerates the new device asynchronously. Retry the latest
        // complete state even if no more input arrives during enumeration.
        if (!dirty || now < next_update) return;
        dirty = !command(submit, update);
        next_update = dirty ? now + 20 : 0;
    }

    void poll(const std::function<void(RumbleEffect)>& send) {
        if (bus == INVALID_HANDLE_VALUE) return;
        const auto now = GetTickCount64();
        flush(now);
        if (!listener.hEvent) return;
        DWORD bytes;
        if (listening && GetOverlappedResult(bus, &listener, &bytes, FALSE)) {
            listening = false;
            if (bytes >= sizeof(Feedback) && feedback.serial == update.serial) {
                bool active = feedback.large || feedback.small;
                motors = {uint16_t(feedback.large * 257), uint16_t(feedback.small * 257), active ? 500u : 0u};
                send(motors);
                refresh = active ? now + 250 : 0;
            }
        } else if (listening && GetLastError() != ERROR_IO_INCOMPLETE) {
            listening = false;
            next_listen = now + 250;
            refresh = 0;
        }
        // XInput sets persistent speeds. Use short renewable effects on the client.
        if (refresh && now >= refresh) {
            send(motors);
            refresh = now + 250;
        }
        if (!listening && now >= next_listen) {
            feedback = {sizeof(Feedback), update.serial, 0, 0, 0, 0};
            auto event = listener.hEvent;
            listener = {};
            listener.hEvent = event;
            listening = DeviceIoControl(bus, notify, &feedback, sizeof(feedback), &feedback, sizeof(feedback),
                                        &bytes, &listener) || GetLastError() == ERROR_IO_PENDING;
            if (!listening) {
                next_listen = now + 250;
                refresh = 0;
            }
        }
    }
};

WindowsInput::WindowsInput() = default;
WindowsInput::~WindowsInput() = default;
void WindowsInput::start(bool gamepad) {
    stop();
    if (gamepad) pad_ = std::make_unique<VirtualPad>();
}
void WindowsInput::stop() { stop_gamepad(); }
void WindowsInput::stop_gamepad() { pad_.reset(); }

void WindowsInput::gamepad(const GamepadState& state, const GamepadState&) {
    if (!pad_) return;
    if (!pad_->attempted && !pad_->connect())
        std::fprintf(stderr, "[ASL/Input] Virtual Xbox 360 controller unavailable. Check ViGEmBus.\n");
    if (pad_->bus == INVALID_HANDLE_VALUE) return;
    const auto report = xbox_report(state);
    if (report != pad_->update.report) {
        pad_->update.report = report;
        pad_->dirty = true;
    }
    pad_->flush(GetTickCount64());
}

void WindowsInput::poll_rumble(const std::function<void(RumbleEffect)>& send) {
    if (pad_) pad_->poll(send);
}
} // namespace asl
