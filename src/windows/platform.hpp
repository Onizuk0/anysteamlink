#pragma once
#include "video/pipeline.hpp"
#include "input/remote_input.hpp"
#include <atomic>
#include <memory>
#include <windows.h>

namespace asl {
class WindowsCapture final : public IScreenCapture {
public:
    explicit WindowsCapture(bool allow_hdr = true);
    ~WindowsCapture() override;
    bool init(int, int, int) override;
    bool grab(CapturedFrame&) override;
    void shutdown() override;
    void set_hdr_allowed(bool allow) override;
    bool hdr10() const override { return hdr10_.load(); }
private:
    struct DxgiState;
    bool init_dxgi();
    bool init_gdi();
    void shutdown_dxgi();
    void shutdown_gdi();
    bool grab_dxgi(CapturedFrame&);
    bool grab_gdi(CapturedFrame&);

    bool allow_hdr_ = true;
    std::atomic<bool> hdr10_{false};
    std::unique_ptr<DxgiState> dxgi_;
    HDC memory_ = nullptr;
    HBITMAP bitmap_ = nullptr;
    HGDIOBJ original_ = nullptr;
    void* pixels_ = nullptr;
    int width_ = 0, height_ = 0;
};

class WindowsInput final : public InputSink {
public:
    WindowsInput();
    ~WindowsInput() override;
    void start(bool gamepad) override;
    void stop() override;
    void gamepad(const GamepadState&, const GamepadState&) override;
    void stop_gamepad() override;
    void poll_rumble(const std::function<void(RumbleEffect)>& send) override;
    void emit(Device device, uint16_t type, uint16_t code, int value) override;
private:
    struct VirtualPad;
    std::unique_ptr<VirtualPad> pad_;
    LONG x_=0, y_=0;
};
}
