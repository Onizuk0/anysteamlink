#include "video/linux_capture.hpp"
#include "video/linux_portal.hpp"

#include <pipewire/pipewire.h>
#include <spa/param/video/format-utils.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <unistd.h>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace asl {
namespace {

uint64_t now_us() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

void copy_to_rgba(const uint8_t* src, int stride, int w, int h, bool swap_rb, std::vector<uint8_t>& dst) {
    dst.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    for (int y = 0; y < h; ++y) {
        const uint8_t* s = src + static_cast<size_t>(y) * static_cast<size_t>(stride);
        uint8_t* d = dst.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
        if (!swap_rb) {
            std::memcpy(d, s, static_cast<size_t>(w) * 4u);
            for (int x = 0; x < w; ++x) d[x * 4 + 3] = 255;
        } else {
            for (int x = 0; x < w; ++x) {
                d[x * 4 + 0] = s[x * 4 + 2];
                d[x * 4 + 1] = s[x * 4 + 1];
                d[x * 4 + 2] = s[x * 4 + 0];
                d[x * 4 + 3] = 255;
            }
        }
    }
}

struct PwWrap {
    LinuxCapture* self;
    int* pw_w; int* pw_h; uint32_t* pw_fmt;
    pw_stream** stream;
    std::mutex* mtx;
    CapturedFrame* latest;
    bool* has_frame;
};

void on_pw_param_changed(void* userdata, uint32_t id, const struct spa_pod* param) {
    if (!param || id != SPA_PARAM_Format) return;
    auto* w = static_cast<PwWrap*>(userdata);
    spa_video_info_raw info{};
    if (spa_format_video_raw_parse(param, &info) < 0) return;
    *w->pw_w = static_cast<int>(info.size.width);
    *w->pw_h = static_cast<int>(info.size.height);
    *w->pw_fmt = static_cast<uint32_t>(info.format);
#ifdef ASL_HAVE_SPA_PQ
    w->self->hdr10_ = (info.format == SPA_VIDEO_FORMAT_xRGB_210LE || info.format == SPA_VIDEO_FORMAT_xBGR_210LE) &&
                     info.transfer_function == SPA_VIDEO_TRANSFER_SMPTE2084 &&
                     info.color_primaries == SPA_VIDEO_COLOR_PRIMARIES_BT2020 &&
                     info.color_range != SPA_VIDEO_COLOR_RANGE_16_235;
#endif
    {
        std::lock_guard lock(*w->mtx);
        *w->has_frame = false;
    }
    std::printf("[ASL/Cap] PipeWire format %dx%d fmt=%u\n", *w->pw_w, *w->pw_h, *w->pw_fmt);
    std::fflush(stdout);
    uint8_t bbuf[512];
    spa_pod_builder pb{};
    spa_pod_builder_init(&pb, bbuf, sizeof(bbuf));
    spa_pod_frame bf{};
    spa_pod_builder_push_object(&pb, &bf, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers);
    spa_pod_builder_add(&pb,
        SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int((1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr)),
        0);
    const spa_pod* bparams[1] = { static_cast<const spa_pod*>(spa_pod_builder_pop(&pb, &bf)) };
    if (*w->stream) pw_stream_update_params(*w->stream, bparams, 1);
}

void on_pw_process(void* userdata) {
    auto* w = static_cast<PwWrap*>(userdata);
    if (!*w->stream) return;
    pw_buffer* b = pw_stream_dequeue_buffer(*w->stream);
    if (!b) return;
    spa_buffer* sb = b->buffer;
    if (sb && sb->n_datas > 0 && sb->datas[0].data &&
        *w->pw_w > 0 && *w->pw_w <= 7680 && *w->pw_h > 0 && *w->pw_h <= 4320) {
        auto* d = &sb->datas[0];
        int stride = (d->chunk && d->chunk->stride > 0) ? d->chunk->stride : (*w->pw_w * 4);
        int max_h = (d->chunk && stride > 0)
            ? int(std::min(uint32_t(*w->pw_h), d->chunk->size / uint32_t(stride))) : *w->pw_h;
        const bool ten_bit = *w->pw_fmt == SPA_VIDEO_FORMAT_xRGB_210LE || *w->pw_fmt == SPA_VIDEO_FORMAT_xBGR_210LE;
        const size_t offset = d->chunk ? d->chunk->offset : 0;
        const auto width_bytes = size_t(*w->pw_w) * 4;
        if (max_h > 0 && stride >= 0 && size_t(stride) >= width_bytes && offset <= d->maxsize &&
            size_t(max_h - 1) * stride + width_bytes <= d->maxsize - offset && (!ten_bit || w->self->hdr10())) {
            bool swap_rb = (*w->pw_fmt == SPA_VIDEO_FORMAT_BGRx || *w->pw_fmt == SPA_VIDEO_FORMAT_BGRA);
            std::lock_guard<std::mutex> lk(*w->mtx);
            w->latest->width = *w->pw_w;
            w->latest->height = max_h;
            w->latest->pts_us = now_us();
            const auto* source = static_cast<const uint8_t*>(d->data) + offset;
            if (ten_bit) {
                w->latest->format = *w->pw_fmt == SPA_VIDEO_FORMAT_xRGB_210LE ? CaptureFormat::PqRgb10 : CaptureFormat::PqBgr10;
                w->latest->rgba.resize(width_bytes * max_h);
                for (int y = 0; y < max_h; ++y)
                    std::memcpy(w->latest->rgba.data() + y * width_bytes, source + size_t(y) * stride, width_bytes);
            } else {
                w->latest->format = CaptureFormat::Rgba8;
                copy_to_rgba(source, stride, *w->pw_w, max_h, swap_rb, w->latest->rgba);
            }
            *w->has_frame = true;
        }
    }
    pw_stream_queue_buffer(*w->stream, b);
}

void on_pw_state_changed(void* u, enum pw_stream_state old_s, enum pw_stream_state state, const char* err) {
    auto* w = static_cast<PwWrap*>(u);
    std::printf("[ASL/Cap] PipeWire state: %s -> %s (%s)\n",
                pw_stream_state_as_string(old_s), pw_stream_state_as_string(state), err ? err : "ok");
    std::fflush(stdout);
    if (state == PW_STREAM_STATE_ERROR) w->self->failed_.store(true);
    if (state == PW_STREAM_STATE_STREAMING) w->self->alive_.store(true);
    else if ((old_s == PW_STREAM_STATE_STREAMING && state != PW_STREAM_STATE_STREAMING) ||
             state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
        w->self->alive_.store(false);
    }
}

static const pw_stream_events kPwEvents = [] {
    pw_stream_events events{};
    events.version = PW_VERSION_STREAM_EVENTS;
    events.state_changed = on_pw_state_changed;
    events.param_changed = on_pw_param_changed;
    events.process = on_pw_process;
    return events;
}();

} // namespace

LinuxCapture::LinuxCapture(std::string restore_token, bool nvfbc, bool hdr)
    : restore_token_(std::move(restore_token)), prefer_nvfbc_(nvfbc), allow_hdr_(hdr) {}

bool LinuxCapture::init(int /*max_w*/, int /*max_h*/, int fps) {
    shutdown();
    failed_ = false;
    const char* wl = std::getenv("WAYLAND_DISPLAY");
    if (wl && *wl) {
        bool cancelled = false;
        if (init_wayland_pipewire(fps, cancelled)) return true;
        if (cancelled) return false;
        std::fprintf(stderr, "[ASL/Cap] PipeWire portal failed, trying X11 SHM fallback\n");
    }
    if (prefer_nvfbc_ && (!wl || !*wl)) {
        auto backend = std::make_unique<NvFbcCapture>();
        if (backend->init(fps)) {
            nvfbc_ = std::move(backend);
            backend_ = "NvFBC";
            alive_ = true;
            std::printf("[ASL/Cap] NvFBC capture started\n");
            return true;
        }
        std::fprintf(stderr, "[ASL/Cap] NvFBC unavailable, trying X11 SHM\n");
    }
    if (init_x11_shm()) { failed_ = false; return true; }
    if (!wl || !*wl) {
        bool cancelled = false;
        if (init_wayland_pipewire(fps, cancelled)) return true;
    }
    failed_ = true;
    return false;
}

bool LinuxCapture::init_wayland_pipewire(int fps, bool& cancelled) {
    auto res = portal::open_screencast(restore_token_);
    cancelled = res.cancelled;
    if (!res.ok || res.pw_fd < 0 || res.node_id == 0) return false;
    pw_fd_ = res.pw_fd;
    pw_node_id_ = res.node_id;
    if (!res.restore_token.empty()) restore_token_ = res.restore_token;

    static bool pw_inited = false;
    if (!pw_inited) { pw_init(nullptr, nullptr); pw_inited = true; }

    pw_loop_ = pw_thread_loop_new("asl-pipewire", nullptr);
    if (!pw_loop_ || pw_thread_loop_start(pw_loop_) < 0) { shutdown(); return false; }
    pw_thread_loop_lock(pw_loop_);
    pw_ctx_ = pw_context_new(pw_thread_loop_get_loop(pw_loop_), nullptr, 0);
    pw_core_ = pw_ctx_ ? pw_context_connect_fd(pw_ctx_, pw_fd_, nullptr, 0) : nullptr;
    if (!pw_core_) { pw_thread_loop_unlock(pw_loop_); shutdown(); return false; }
    pw_fd_ = -1; // owned by pw_core now

    pw_properties* props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE, "Screen",
        nullptr);
    pw_stream_ = pw_stream_new(pw_core_, "AnySteamLink Capture", props);
    if (!pw_stream_) { pw_thread_loop_unlock(pw_loop_); shutdown(); return false; }

    auto* wrap = new PwWrap{this, &pw_w_, &pw_h_, &pw_fmt_, &pw_stream_, &frame_mtx_, &latest_, &has_frame_};
    pw_listener_ = reinterpret_cast<spa_hook*>(new spa_hook{});
    // Store wrap pointer in x_shminfo_ (unused in PW mode) for cleanup in shutdown
    x_shminfo_ = wrap;
    use_pipewire_ = true;
    pw_stream_add_listener(pw_stream_, pw_listener_, &kPwEvents, wrap);

    uint8_t pod_buf[1024];
    spa_pod_builder b{};
    spa_pod_builder_init(&b, pod_buf, sizeof(pod_buf));
    spa_pod_frame f_obj{}, f_fmt{};
    spa_pod_builder_push_object(&b, &f_obj, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat);
    spa_pod_builder_add(&b,
        SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
        SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        0);
    spa_pod_builder_prop(&b, SPA_FORMAT_VIDEO_format, 0);
    spa_pod_builder_push_choice(&b, &f_fmt, SPA_CHOICE_Enum, 0);
    spa_pod_builder_id(&b, SPA_VIDEO_FORMAT_BGRx);
    spa_pod_builder_id(&b, SPA_VIDEO_FORMAT_BGRx);
    spa_pod_builder_id(&b, SPA_VIDEO_FORMAT_BGRA);
    spa_pod_builder_id(&b, SPA_VIDEO_FORMAT_RGBx);
    spa_pod_builder_id(&b, SPA_VIDEO_FORMAT_RGBA);
    spa_pod_builder_pop(&b, &f_fmt);
    spa_rectangle def_sz{1920, 1080}, min_sz{320, 240}, max_sz{3840, 2160};
    spa_fraction def_fps{static_cast<uint32_t>(std::clamp(fps, 15, 120)), 1}, min_fps{0, 1}, max_fps{1000, 1};
    spa_pod_builder_add(&b,
        SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&def_sz, &min_sz, &max_sz),
        SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&def_fps, &min_fps, &max_fps),
        0);
    const auto* sdr_params = static_cast<const spa_pod*>(spa_pod_builder_pop(&b, &f_obj));
    const spa_pod* params[2] = {sdr_params};
    uint32_t param_count = 1;
#ifdef ASL_HAVE_SPA_PQ
    uint8_t hdr_pod[512];
    if (allow_hdr_) {
        spa_pod_builder hdr{};
        spa_pod_builder_init(&hdr, hdr_pod, sizeof(hdr_pod));
        params[0] = static_cast<const spa_pod*>(spa_pod_builder_add_object(&hdr,
            SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType, SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(3, SPA_VIDEO_FORMAT_xRGB_210LE,
                                                          SPA_VIDEO_FORMAT_xRGB_210LE, SPA_VIDEO_FORMAT_xBGR_210LE),
            SPA_FORMAT_VIDEO_colorRange, SPA_POD_Id(SPA_VIDEO_COLOR_RANGE_0_255),
            SPA_FORMAT_VIDEO_transferFunction, SPA_POD_Id(SPA_VIDEO_TRANSFER_SMPTE2084),
            SPA_FORMAT_VIDEO_colorPrimaries, SPA_POD_Id(SPA_VIDEO_COLOR_PRIMARIES_BT2020),
            SPA_FORMAT_VIDEO_size, SPA_POD_CHOICE_RANGE_Rectangle(&def_sz, &min_sz, &max_sz),
            SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&def_fps, &min_fps, &max_fps)));
        params[1] = sdr_params;
        param_count = 2;
    }
#endif

    int rc = pw_stream_connect(pw_stream_, PW_DIRECTION_INPUT, pw_node_id_,
        static_cast<pw_stream_flags>(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS), params, param_count);
    pw_thread_loop_unlock(pw_loop_);
    if (rc < 0) { shutdown(); return false; }

    alive_.store(true);
    backend_ = "PipeWire Portal";
    std::printf("[ASL/Cap] Started PipeWire ScreenCast (node=%u)\n", pw_node_id_);
    std::fflush(stdout);
    return true;
}

bool LinuxCapture::init_x11_shm() {
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) return false;
    if (!XShmQueryExtension(dpy)) { XCloseDisplay(dpy); return false; }
    int scr = DefaultScreen(dpy);
    x_w_ = DisplayWidth(dpy, scr);
    x_h_ = DisplayHeight(dpy, scr);
    auto* shm = new XShmSegmentInfo{};
    XImage* img = XShmCreateImage(dpy, DefaultVisual(dpy, scr), DefaultDepth(dpy, scr),
                                  ZPixmap, nullptr, shm, x_w_, x_h_);
    if (!img) { delete shm; XCloseDisplay(dpy); return false; }
    shm->shmid = shmget(IPC_PRIVATE, static_cast<size_t>(img->bytes_per_line) * x_h_, IPC_CREAT | 0600);
    if (shm->shmid < 0) { XDestroyImage(img); delete shm; XCloseDisplay(dpy); return false; }
    shm->shmaddr = img->data = static_cast<char*>(shmat(shm->shmid, nullptr, 0));
    if (shm->shmaddr == reinterpret_cast<char*>(-1) || !shm->shmaddr) {
        shmctl(shm->shmid, IPC_RMID, nullptr);
        XDestroyImage(img); delete shm; XCloseDisplay(dpy);
        return false;
    }
    shm->readOnly = False;
    static bool s_xshm_error = false;
    s_xshm_error = false;
    auto prev_handler = XSetErrorHandler([](Display*, XErrorEvent*) -> int {
        s_xshm_error = true;
        return 0;
    });
    const Status attached = XShmAttach(dpy, shm);
    XSync(dpy, False);
    XSetErrorHandler(prev_handler);
    shmctl(shm->shmid, IPC_RMID, nullptr);
    if (!attached || s_xshm_error) {
        shmdt(shm->shmaddr);
        XDestroyImage(img); delete shm; XCloseDisplay(dpy);
        return false;
    }

    x_dpy_ = dpy; x_img_ = img; x_shminfo_ = shm;
    use_pipewire_ = false;
    alive_.store(true);
    backend_ = "X11 MIT-SHM";
    std::printf("[ASL/Cap] Started X11 MIT-SHM (%dx%d)\n", x_w_, x_h_);
    std::fflush(stdout);
    return true;
}

bool LinuxCapture::grab_x11_shm(CapturedFrame& out) {
    out.format = CaptureFormat::Rgba8;
    auto* dpy = static_cast<Display*>(x_dpy_);
    auto* img = static_cast<XImage*>(x_img_);
    if (!dpy || !img) return false;
    if (!XShmGetImage(dpy, DefaultRootWindow(dpy), img, 0, 0, AllPlanes)) return false;
    out.width = x_w_; out.height = x_h_; out.pts_us = now_us();
    copy_to_rgba(reinterpret_cast<const uint8_t*>(img->data), img->bytes_per_line, x_w_, x_h_, true, out.rgba);
    return true;
}

bool LinuxCapture::grab(CapturedFrame& out) {
    if (nvfbc_) return nvfbc_->grab(out);
    if (use_pipewire_) {
        std::lock_guard<std::mutex> lk(frame_mtx_);
        if (!has_frame_) return false;
        out = latest_;
        return true;
    }
    return grab_x11_shm(out);
}

void LinuxCapture::shutdown() {
    nvfbc_.reset();
    hdr10_ = false;
    if (pw_loop_) {
        pw_thread_loop_stop(pw_loop_);
        if (pw_stream_) { pw_stream_destroy(pw_stream_); pw_stream_ = nullptr; }
        if (pw_core_) { pw_core_disconnect(pw_core_); pw_core_ = nullptr; }
        if (pw_ctx_) { pw_context_destroy(pw_ctx_); pw_ctx_ = nullptr; }
        pw_thread_loop_destroy(pw_loop_); pw_loop_ = nullptr;
    }
    if (pw_listener_) { delete pw_listener_; pw_listener_ = nullptr; }
    if (pw_fd_ >= 0) { close(pw_fd_); pw_fd_ = -1; }
    if (use_pipewire_ && x_shminfo_) {
        delete static_cast<PwWrap*>(x_shminfo_); x_shminfo_ = nullptr;
    } else if (x_dpy_) {
        auto* dpy = static_cast<Display*>(x_dpy_);
        auto* img = static_cast<XImage*>(x_img_);
        auto* shm = static_cast<XShmSegmentInfo*>(x_shminfo_);
        if (shm) { XShmDetach(dpy, shm); if (shm->shmaddr) shmdt(shm->shmaddr); delete shm; }
        if (img) XDestroyImage(img);
        XCloseDisplay(dpy);
        x_dpy_ = nullptr; x_img_ = nullptr; x_shminfo_ = nullptr;
    }
    use_pipewire_ = false;
    has_frame_ = false;
    alive_.store(false);
    latest_ = {};
}

} // namespace asl
