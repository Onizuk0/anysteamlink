#pragma once
#include "video/nvfbc_capture.hpp"
#include <atomic>
#include <mutex>
#include <string>

struct pw_thread_loop;
struct pw_context;
struct pw_core;
struct pw_stream;
struct spa_hook;

namespace asl {

class LinuxCapture : public IScreenCapture {
public:
    explicit LinuxCapture(std::string restore_token = "", bool nvfbc = false, bool hdr = true);
    ~LinuxCapture() override { shutdown(); }

    bool init(int max_w, int max_h, int fps) override;
    bool grab(CapturedFrame& out) override;
    bool hdr10() const override { return hdr10_; }
    std::atomic<bool> hdr10_{false};
    void shutdown() override;

    const std::string& restore_token() const { return restore_token_; }
    const std::string& backend_name() const { return backend_; }
    bool is_alive() const override { return alive_.load(); }
    bool failed() const override { return failed_.load(); }
    std::atomic<bool> alive_{false}, failed_{false};

private:
    bool init_wayland_pipewire(int fps, bool& cancelled);
    bool init_x11_shm();
    bool grab_x11_shm(CapturedFrame& out);

    std::string restore_token_;
    std::string backend_ = "none";
    bool use_pipewire_ = false;
    bool prefer_nvfbc_, allow_hdr_;
    std::unique_ptr<NvFbcCapture> nvfbc_;

    // PipeWire state
    int pw_fd_ = -1;
    uint32_t pw_node_id_ = 0;
    pw_thread_loop* pw_loop_ = nullptr;
    pw_context* pw_ctx_ = nullptr;
    pw_core* pw_core_ = nullptr;
    pw_stream* pw_stream_ = nullptr;
    spa_hook* pw_listener_ = nullptr;
    int pw_w_ = 0, pw_h_ = 0;
    uint32_t pw_fmt_ = 0;

    // X11 SHM state (opaque pointers to keep X11 headers out of header)
    void* x_dpy_ = nullptr;
    void* x_img_ = nullptr;
    void* x_shminfo_ = nullptr;
    int x_w_ = 0, x_h_ = 0;

    std::mutex frame_mtx_;
    CapturedFrame latest_;
    bool has_frame_ = false;
};

} // namespace asl
