#include "video/nvfbc_capture.hpp"

#ifdef ASL_HAVE_NVFBC
#include <NvFBC.h>
#include <dlfcn.h>
#include <cstdio>

namespace asl {
struct NvFbcCapture::State {
    void* library = nullptr;
    NVFBC_API_FUNCTION_LIST api{};
    NVFBC_SESSION_HANDLE handle{};
    bool has_handle = false, has_session = false;
    void* buffer = nullptr;

    bool bind() {
        NVFBC_BIND_CONTEXT_PARAMS params{};
        params.dwVersion = NVFBC_BIND_CONTEXT_PARAMS_VER;
        return api.nvFBCBindContext(handle, &params) == NVFBC_SUCCESS;
    }

    void release() {
        NVFBC_RELEASE_CONTEXT_PARAMS params{};
        params.dwVersion = NVFBC_RELEASE_CONTEXT_PARAMS_VER;
        api.nvFBCReleaseContext(handle, &params);
    }

    ~State() {
        if (has_handle) {
            bind();
            if (has_session) {
                NVFBC_DESTROY_CAPTURE_SESSION_PARAMS params{};
                params.dwVersion = NVFBC_DESTROY_CAPTURE_SESSION_PARAMS_VER;
                api.nvFBCDestroyCaptureSession(handle, &params);
            }
            NVFBC_DESTROY_HANDLE_PARAMS params{};
            params.dwVersion = NVFBC_DESTROY_HANDLE_PARAMS_VER;
            api.nvFBCDestroyHandle(handle, &params);
        }
        if (library) dlclose(library);
    }
};

NvFbcCapture::NvFbcCapture() = default;
NvFbcCapture::~NvFbcCapture() = default;

bool NvFbcCapture::init(int fps) {
    state_.reset();
    auto state = std::make_unique<State>();
    state->library = dlopen("libnvidia-fbc.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!state->library) return false;
    using Create = NVFBCSTATUS (NVFBCAPI *)(NVFBC_API_FUNCTION_LIST*);
    auto create = reinterpret_cast<Create>(dlsym(state->library, "NvFBCCreateInstance"));
    state->api.dwVersion = NVFBC_VERSION;
    if (!create || create(&state->api) != NVFBC_SUCCESS) return false;

    NVFBC_CREATE_HANDLE_PARAMS handle{};
    handle.dwVersion = NVFBC_CREATE_HANDLE_PARAMS_VER;
    if (state->api.nvFBCCreateHandle(&state->handle, &handle) != NVFBC_SUCCESS) return false;
    state->has_handle = true;

    NVFBC_CREATE_CAPTURE_SESSION_PARAMS session{};
    session.dwVersion = NVFBC_CREATE_CAPTURE_SESSION_PARAMS_VER;
    session.eCaptureType = NVFBC_CAPTURE_TO_SYS;
    session.eTrackingType = NVFBC_TRACKING_SCREEN;
    session.bWithCursor = NVFBC_TRUE;
    session.dwSamplingRateMs = std::max(1, 1000 / std::max(1, fps));
    if (state->api.nvFBCCreateCaptureSession(state->handle, &session) != NVFBC_SUCCESS) return false;
    state->has_session = true;

    NVFBC_TOSYS_SETUP_PARAMS setup{};
    setup.dwVersion = NVFBC_TOSYS_SETUP_PARAMS_VER;
    setup.eBufferFormat = NVFBC_BUFFER_FORMAT_RGBA;
    setup.ppBuffer = &state->buffer;
    if (state->api.nvFBCToSysSetUp(state->handle, &setup) != NVFBC_SUCCESS) return false;
    state->release();
    state_ = std::move(state);
    CapturedFrame probe;
    if (!grab(probe)) {
        state_.reset();
        return false;
    }
    return true;
}

bool NvFbcCapture::grab(CapturedFrame& frame) {
    if (!state_ || !state_->bind()) return false;
    NVFBC_FRAME_GRAB_INFO info{};
    NVFBC_TOSYS_GRAB_FRAME_PARAMS params{};
    params.dwVersion = NVFBC_TOSYS_GRAB_FRAME_PARAMS_VER;
    params.dwFlags = NVFBC_TOSYS_GRAB_FLAGS_NOWAIT_IF_NEW_FRAME_READY;
    params.dwTimeoutMs = 50;
    params.pFrameGrabInfo = &info;
    const bool ok = state_->api.nvFBCToSysGrabFrame(state_->handle, &params) == NVFBC_SUCCESS;
    if (ok && state_->buffer && info.dwWidth && info.dwWidth <= 7680 && info.dwHeight && info.dwHeight <= 4320 &&
        info.dwByteSize == size_t(info.dwWidth) * info.dwHeight * 4) {
        const auto* data = static_cast<const uint8_t*>(state_->buffer);
        frame.rgba.assign(data, data + info.dwByteSize);
        frame.width = info.dwWidth;
        frame.height = info.dwHeight;
        frame.pts_us = info.ulTimestampUs;
        frame.format = CaptureFormat::Rgba8;
        state_->release();
        return true;
    }
    state_->release();
    return false;
}
}
#else
namespace asl {
struct NvFbcCapture::State {};
NvFbcCapture::NvFbcCapture() = default;
NvFbcCapture::~NvFbcCapture() = default;
bool NvFbcCapture::init(int) { return false; }
bool NvFbcCapture::grab(CapturedFrame&) { return false; }
}
#endif
