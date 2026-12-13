#include "windows/platform.hpp"
#include "audio/audio.hpp"
#include <d3d11.h>
#include <dxgi1_6.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>

namespace asl {
namespace {
using Microsoft::WRL::ComPtr;

struct HdrTables {
    std::array<float, 65536> fp16_to_nits10k{};
    std::array<float, 256> srgb8_to_nits10k{};
    std::array<uint16_t, 31744> float_bits_to_pq10{};
    std::array<uint8_t, 4097> linear_to_srgb8{};

    HdrTables() {
        for (uint32_t h = 0; h < 65536; ++h) {
            const uint32_t s = (h >> 15) & 1u;
            const uint32_t e = (h >> 10) & 0x1Fu;
            const uint32_t m = h & 0x3FFu;
            float scrgb = 0.0f;
            if (e == 31u) {
                scrgb = (m != 0u) ? 0.0f : (s ? 0.0f : 125.0f);
            } else if (e == 0u) {
                scrgb = (s ? -1.0f : 1.0f) * std::ldexp(static_cast<float>(m), -24);
            } else {
                scrgb = (s ? -1.0f : 1.0f) * std::ldexp(static_cast<float>(m + 1024u), static_cast<int>(e) - 25);
            }
            // scRGB 1.0 == 80 nits; PQ 1.0 == 10,000 nits (80 / 10000 = 0.008).
            fp16_to_nits10k[h] = scrgb * 0.008f;
        }
        for (uint32_t i = 0; i < 256; ++i) {
            const double x = i / 255.0;
            const double lin = (x <= 0.04045) ? (x / 12.92) : std::pow((x + 0.055) / 1.055, 2.4);
            srgb8_to_nits10k[i] = static_cast<float>(lin * 0.008);
        }
        constexpr double m1 = 2610.0 / 16384.0;
        constexpr double m2 = 2523.0 / 32.0;
        constexpr double c1 = 3424.0 / 4096.0;
        constexpr double c2 = 2413.0 / 128.0;
        constexpr double c3 = 2392.0 / 128.0;
        for (uint32_t idx = 0; idx < float_bits_to_pq10.size(); ++idx) {
            const uint32_t mid_bits = 0x30000000u + (idx << 13) + (1u << 12);
            float y = 0.0f;
            std::memcpy(&y, &mid_bits, sizeof(y));
            const double ym1 = std::pow(static_cast<double>(y), m1);
            const double pq = std::pow((c1 + c2 * ym1) / (1.0 + c3 * ym1), m2);
            float_bits_to_pq10[idx] = static_cast<uint16_t>(std::clamp<long>(std::lround(pq * 1023.0), 0L, 1023L));
        }
        for (size_t i = 0; i < linear_to_srgb8.size(); ++i) {
            const double x = i / 4096.0;
            const double y = (x <= 0.0031308) ? (12.92 * x) : (1.055 * std::pow(x, 1.0 / 2.4) - 0.055);
            linear_to_srgb8[i] = static_cast<uint8_t>(std::clamp<long>(std::lround(y * 255.0), 0L, 255L));
        }
    }

    uint32_t linear_to_pq10(float y) const {
        if (!(y > 0.0f)) return 0u;
        if (y >= 1.0f) return 1023u;
        uint32_t bits = 0;
        std::memcpy(&bits, &y, sizeof(bits));
        if (bits <= 0x30000000u) return 0u;
        const uint32_t idx = (bits - 0x30000000u) >> 13;
        return idx < float_bits_to_pq10.size() ? float_bits_to_pq10[idx] : 1023u;
    }

    uint32_t bt709_nits10k_to_pq_bgr10(float r709, float g709, float b709) const {
        const float r2020 = 0.6274039f * r709 + 0.3292830f * g709 + 0.0433131f * b709;
        const float g2020 = 0.0690973f * r709 + 0.9195404f * g709 + 0.0113623f * b709;
        const float b2020 = 0.0163914f * r709 + 0.0880133f * g709 + 0.8955953f * b709;
        const uint32_t r10 = linear_to_pq10(r2020);
        const uint32_t g10 = linear_to_pq10(g2020);
        const uint32_t b10 = linear_to_pq10(b2020);
        return r10 | (g10 << 10) | (b10 << 20) | (3u << 30);
    }
};

const HdrTables& hdr_tables() {
    static const HdrTables tables;
    return tables;
}

uint64_t monotonic_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
} // namespace

struct WindowsCapture::DxgiState {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIOutput1> output1;
    ComPtr<IDXGIOutputDuplication> dupl;
    ComPtr<ID3D11Texture2D> staging;
    D3D11_TEXTURE2D_DESC staging_desc{};
    std::vector<uint8_t> row_scratch;
    CapturedFrame latest;
    bool has_latest = false;
    bool tried_dxgi = false;
    uint64_t next_retry_ms = 0;

    bool ptr_visible = false;
    int ptr_x = 0, ptr_y = 0;
    DXGI_OUTDUPL_POINTER_SHAPE_INFO ptr_info{};
    std::vector<uint8_t> ptr_shape;
};

WindowsCapture::WindowsCapture(bool allow_hdr) : allow_hdr_(allow_hdr) {}
WindowsCapture::~WindowsCapture() { shutdown(); }

void WindowsCapture::set_hdr_allowed(bool allow) {
    allow_hdr_ = allow;
    if (!dxgi_) return;
    bool output_is_hdr = false;
    ComPtr<IDXGIFactory1> factory;
    if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        for (UINT ai = 0; !output_is_hdr; ++ai) {
            ComPtr<IDXGIAdapter1> adapter;
            if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) break;
            if (!adapter) continue;
            DXGI_ADAPTER_DESC1 adesc{};
            if (FAILED(adapter->GetDesc1(&adesc)) || (adesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
            for (UINT oi = 0;; ++oi) {
                ComPtr<IDXGIOutput> output;
                if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) break;
                if (!output) continue;
                DXGI_OUTPUT_DESC odesc{};
                if (FAILED(output->GetDesc(&odesc)) || !odesc.AttachedToDesktop) continue;
                const bool is_primary = odesc.DesktopCoordinates.left <= 0 && odesc.DesktopCoordinates.top <= 0 &&
                                        odesc.DesktopCoordinates.right > 0 && odesc.DesktopCoordinates.bottom > 0;
                ComPtr<IDXGIOutput6> out6;
                DXGI_OUTPUT_DESC1 desc1{};
                if (SUCCEEDED(output.As(&out6)) && SUCCEEDED(out6->GetDesc1(&desc1))) {
                    if (desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)
                        output_is_hdr = true;
                }
                if (is_primary) break;
            }
        }
    }
    const bool want_hdr = allow_hdr_ && output_is_hdr;
    if (want_hdr != hdr10_.load() || !dxgi_->dupl) {
        init_dxgi();
    }
}

bool WindowsCapture::init(int, int, int) {
    shutdown();
    if (init_dxgi()) return true;
    return init_gdi();
}

bool WindowsCapture::init_dxgi() {
    shutdown_dxgi();
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

    ComPtr<IDXGIAdapter1> chosen_adapter;
    ComPtr<IDXGIOutput> chosen_output;
    DXGI_OUTPUT_DESC chosen_desc{};

    for (UINT ai = 0;; ++ai) {
        ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(ai, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        if (!adapter) continue;
        DXGI_ADAPTER_DESC1 adesc{};
        if (FAILED(adapter->GetDesc1(&adesc)) || (adesc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;

        for (UINT oi = 0;; ++oi) {
            ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(oi, &output) == DXGI_ERROR_NOT_FOUND) break;
            if (!output) continue;
            DXGI_OUTPUT_DESC odesc{};
            if (FAILED(output->GetDesc(&odesc)) || !odesc.AttachedToDesktop) continue;
            const bool is_primary = odesc.DesktopCoordinates.left <= 0 && odesc.DesktopCoordinates.top <= 0 &&
                                    odesc.DesktopCoordinates.right > 0 && odesc.DesktopCoordinates.bottom > 0;
            if (!chosen_output || is_primary) {
                chosen_adapter = adapter;
                chosen_output = output;
                chosen_desc = odesc;
                if (is_primary) break;
            }
        }
        if (chosen_output && chosen_desc.DesktopCoordinates.left <= 0 && chosen_desc.DesktopCoordinates.top <= 0 &&
            chosen_desc.DesktopCoordinates.right > 0 && chosen_desc.DesktopCoordinates.bottom > 0)
            break;
    }
    if (!chosen_adapter || !chosen_output) return false;

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0,
    };
    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDevice(chosen_adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 4, D3D11_SDK_VERSION,
                                 &device, &fl, &context)))
        return false;

    ComPtr<IDXGIOutput1> output1;
    if (FAILED(chosen_output.As(&output1))) return false;

    bool output_is_hdr = false;
    ComPtr<IDXGIOutput6> output6;
    if (SUCCEEDED(chosen_output.As(&output6))) {
        DXGI_OUTPUT_DESC1 desc1{};
        if (SUCCEEDED(output6->GetDesc1(&desc1))) {
            output_is_hdr = (desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020);
        }
    }

    const bool want_hdr = allow_hdr_ && output_is_hdr;
    bool using_hdr = false;
    ComPtr<IDXGIOutputDuplication> dupl;
    ComPtr<IDXGIOutput5> output5;
    if (SUCCEEDED(chosen_output.As(&output5))) {
        if (want_hdr) {
            const DXGI_FORMAT hdr_formats[] = {
                DXGI_FORMAT_R16G16B16A16_FLOAT,
                DXGI_FORMAT_R10G10B10A2_UNORM,
                DXGI_FORMAT_B8G8R8A8_UNORM,
                DXGI_FORMAT_R8G8B8A8_UNORM,
            };
            if (SUCCEEDED(output5->DuplicateOutput1(device.Get(), 0, 4, hdr_formats, &dupl)))
                using_hdr = true;
        }
        if (!dupl) {
            const DXGI_FORMAT sdr_formats[] = {
                DXGI_FORMAT_B8G8R8A8_UNORM,
                DXGI_FORMAT_R8G8B8A8_UNORM,
            };
            output5->DuplicateOutput1(device.Get(), 0, 2, sdr_formats, &dupl);
        }
    }
    if (!dupl && FAILED(output1->DuplicateOutput(device.Get(), &dupl)))
        return false;

    DXGI_OUTDUPL_DESC ddesc{};
    dupl->GetDesc(&ddesc);
    const int w = static_cast<int>(ddesc.ModeDesc.Width);
    const int h = static_cast<int>(ddesc.ModeDesc.Height);
    if (w <= 0 || h <= 0) return false;

    auto state = std::make_unique<DxgiState>();
    state->device = std::move(device);
    state->context = std::move(context);
    state->output1 = std::move(output1);
    state->dupl = std::move(dupl);
    state->tried_dxgi = true;

    width_ = w;
    height_ = h;
    hdr10_.store(using_hdr);
    dxgi_ = std::move(state);
    if (using_hdr) hdr_tables(); // Precompute LUTs before streaming begins.

    std::printf("[ASL/Cap] Started DXGI Desktop Duplication (%dx%d%s)\n",
                width_, height_, using_hdr ? ", HDR10" : "");
    std::fflush(stdout);

    CapturedFrame prime;
    grab_dxgi(prime);
    return true;
}

bool WindowsCapture::init_gdi() {
    shutdown_gdi();
    hdr10_.store(false);
    width_=GetSystemMetrics(SM_CXSCREEN);
    height_=GetSystemMetrics(SM_CYSCREEN);
    if (width_ <= 0 || height_ <= 0) return false;
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=width_;
    info.bmiHeader.biHeight=-height_;
    info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;
    HDC screen=GetDC(nullptr);
    if (!screen) return false;
    memory_=CreateCompatibleDC(screen);
    bitmap_=CreateDIBSection(screen,&info,DIB_RGB_COLORS,&pixels_,nullptr,0);
    ReleaseDC(nullptr,screen);
    if (bitmap_ && memory_) original_=SelectObject(memory_,bitmap_);
    if (original_ && original_!=HGDI_ERROR) {
        std::printf("[ASL/Cap] Started GDI BitBlt (%dx%d)\n", width_, height_);
        std::fflush(stdout);
        return true;
    }
    shutdown_gdi();
    return false;
}

void WindowsCapture::shutdown_dxgi() {
    dxgi_.reset();
}

void WindowsCapture::shutdown_gdi() {
    if (original_ && original_!=HGDI_ERROR) SelectObject(memory_,original_);
    if (bitmap_) DeleteObject(bitmap_);
    if (memory_) DeleteDC(memory_);
    original_=nullptr;
    bitmap_=nullptr;
    memory_=nullptr;
    pixels_=nullptr;
}

void WindowsCapture::shutdown() {
    shutdown_dxgi();
    shutdown_gdi();
    hdr10_.store(false);
}

namespace {
void composite_dxgi_cursor(CapturedFrame& frame, bool visible, int px, int py,
                           const DXGI_OUTDUPL_POINTER_SHAPE_INFO& info, const std::vector<uint8_t>& shape) {
    if (!visible || shape.empty() || info.Width == 0 || info.Height == 0 || frame.width <= 0 || frame.height <= 0)
        return;
    const int cw = static_cast<int>(info.Width);
    const int ch = (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME)
                       ? static_cast<int>(info.Height / 2)
                       : static_cast<int>(info.Height);
    if (cw <= 0 || ch <= 0) return;

    const int ox = px - static_cast<int>(info.HotSpot.x);
    const int oy = py - static_cast<int>(info.HotSpot.y);
    const bool is_hdr = (frame.format == CaptureFormat::PqBgr10);
    const auto* tables = is_hdr ? &hdr_tables() : nullptr;
    // 200-nit paper white for cursor visibility on HDR desktop (200 / 80 = 2.5x).
    constexpr float kHdrCursorGain = 2.5f;

    auto write_rgb = [&](uint8_t* dst, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha) {
        if (alpha == 0) return;
        if (!is_hdr) {
            if (alpha == 255) {
                dst[0] = r; dst[1] = g; dst[2] = b; dst[3] = 255;
            } else {
                const uint32_t inv = 255u - alpha;
                dst[0] = static_cast<uint8_t>((uint32_t(r) * alpha + uint32_t(dst[0]) * inv) / 255u);
                dst[1] = static_cast<uint8_t>((uint32_t(g) * alpha + uint32_t(dst[1]) * inv) / 255u);
                dst[2] = static_cast<uint8_t>((uint32_t(b) * alpha + uint32_t(dst[2]) * inv) / 255u);
                dst[3] = 255;
            }
        } else {
            if (alpha < 128) return;
            const uint32_t packed = tables->bt709_nits10k_to_pq_bgr10(
                tables->srgb8_to_nits10k[r] * kHdrCursorGain,
                tables->srgb8_to_nits10k[g] * kHdrCursorGain,
                tables->srgb8_to_nits10k[b] * kHdrCursorGain);
            std::memcpy(dst, &packed, sizeof(packed));
        }
    };

    auto invert_pixel = [&](uint8_t* dst) {
        if (!is_hdr) {
            dst[0] ^= 0xFF; dst[1] ^= 0xFF; dst[2] ^= 0xFF; dst[3] = 255;
        } else {
            uint32_t packed = 0;
            std::memcpy(&packed, dst, sizeof(packed));
            const uint32_t lum = ((packed & 0x3FFu) + ((packed >> 10) & 0x3FFu) + ((packed >> 20) & 0x3FFu)) / 3u;
            const uint32_t c = (lum > 520u) ? 64u : 760u;
            const uint32_t out = c | (c << 10) | (c << 20) | (3u << 30);
            std::memcpy(dst, &out, sizeof(out));
        }
    };

    for (int cy = 0; cy < ch; ++cy) {
        const int dy = oy + cy;
        if (dy < 0 || dy >= frame.height) continue;
        uint8_t* dst_row = frame.rgba.data() + (static_cast<size_t>(dy) * frame.width) * 4u;

        if (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_COLOR) {
            const size_t row_off = static_cast<size_t>(cy) * info.Pitch;
            if (row_off + static_cast<size_t>(cw) * 4u > shape.size()) break;
            const uint8_t* srow = shape.data() + row_off;
            for (int cx = 0; cx < cw; ++cx) {
                const int dx = ox + cx;
                if (dx < 0 || dx >= frame.width) continue;
                const uint8_t b = srow[cx * 4 + 0], g = srow[cx * 4 + 1], r = srow[cx * 4 + 2], a = srow[cx * 4 + 3];
                write_rgb(dst_row + dx * 4, r, g, b, a);
            }
        } else if (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR) {
            const size_t row_off = static_cast<size_t>(cy) * info.Pitch;
            if (row_off + static_cast<size_t>(cw) * 4u > shape.size()) break;
            const uint8_t* srow = shape.data() + row_off;
            for (int cx = 0; cx < cw; ++cx) {
                const int dx = ox + cx;
                if (dx < 0 || dx >= frame.width) continue;
                const uint8_t b = srow[cx * 4 + 0], g = srow[cx * 4 + 1], r = srow[cx * 4 + 2], m = srow[cx * 4 + 3];
                if (m == 0) {
                    write_rgb(dst_row + dx * 4, r, g, b, 255);
                } else if (r || g || b) {
                    invert_pixel(dst_row + dx * 4);
                }
            }
        } else if (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) {
            const size_t and_off = static_cast<size_t>(cy) * info.Pitch;
            const size_t xor_off = static_cast<size_t>(cy + ch) * info.Pitch;
            if (xor_off + ((cw + 7) / 8) > shape.size()) break;
            for (int cx = 0; cx < cw; ++cx) {
                const int dx = ox + cx;
                if (dx < 0 || dx >= frame.width) continue;
                const uint8_t bit = static_cast<uint8_t>(0x80u >> (cx & 7));
                const bool and_b = (shape[and_off + (cx >> 3)] & bit) != 0;
                const bool xor_b = (shape[xor_off + (cx >> 3)] & bit) != 0;
                if (!and_b && !xor_b) write_rgb(dst_row + dx * 4, 0, 0, 0, 255);
                else if (!and_b && xor_b) write_rgb(dst_row + dx * 4, 255, 255, 255, 255);
                else if (and_b && xor_b) invert_pixel(dst_row + dx * 4);
            }
        }
    }
}
} // namespace

bool WindowsCapture::grab_dxgi(CapturedFrame& frame) {
    if (!dxgi_ || !dxgi_->dupl) return false;

    DXGI_OUTDUPL_FRAME_INFO fi{};
    ComPtr<IDXGIResource> resource;
    const UINT timeout_ms = dxgi_->has_latest ? 2u : 80u;
    const HRESULT hr = dxgi_->dupl->AcquireNextFrame(timeout_ms, &fi, &resource);

    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        if (!dxgi_->has_latest) return false;
        frame = dxgi_->latest;
        composite_dxgi_cursor(frame, dxgi_->ptr_visible, dxgi_->ptr_x, dxgi_->ptr_y,
                              dxgi_->ptr_info, dxgi_->ptr_shape);
        return true;
    }

    if (FAILED(hr)) {
        if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL ||
            hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            const bool keep_hdr = hdr10_.load();
            CapturedFrame saved = std::move(dxgi_->latest);
            const bool had_saved = dxgi_->has_latest;
            dxgi_->dupl.Reset();
            const uint64_t now = monotonic_ms();
            if (now >= dxgi_->next_retry_ms) {
                if (init_dxgi() && dxgi_ && dxgi_->has_latest) {
                    frame = dxgi_->latest;
                    composite_dxgi_cursor(frame, dxgi_->ptr_visible, dxgi_->ptr_x, dxgi_->ptr_y,
                                          dxgi_->ptr_info, dxgi_->ptr_shape);
                    return true;
                }
            }
            if (had_saved) {
                if (!dxgi_) {
                    dxgi_ = std::make_unique<DxgiState>();
                    hdr10_.store(keep_hdr);
                }
                dxgi_->next_retry_ms = now + 250;
                dxgi_->latest = std::move(saved);
                dxgi_->has_latest = true;
                frame = dxgi_->latest;
                return true;
            }
        }
        return false;
    }

    struct ReleaseGuard {
        IDXGIOutputDuplication* dupl;
        ~ReleaseGuard() { if (dupl) dupl->ReleaseFrame(); }
    } release_guard{dxgi_->dupl.Get()};

    if (fi.LastMouseUpdateTime.QuadPart != 0) {
        dxgi_->ptr_visible = fi.PointerPosition.Visible != FALSE;
        dxgi_->ptr_x = fi.PointerPosition.Position.x;
        dxgi_->ptr_y = fi.PointerPosition.Position.y;
        if (fi.PointerShapeBufferSize > 0) {
            dxgi_->ptr_shape.resize(fi.PointerShapeBufferSize);
            UINT req = 0;
            DXGI_OUTDUPL_POINTER_SHAPE_INFO sinfo{};
            if (SUCCEEDED(dxgi_->dupl->GetFramePointerShape(fi.PointerShapeBufferSize,
                                                            dxgi_->ptr_shape.data(), &req, &sinfo))) {
                dxgi_->ptr_info = sinfo;
            } else {
                dxgi_->ptr_shape.clear();
            }
        }
    }

    if ((fi.LastPresentTime.QuadPart != 0 || !dxgi_->has_latest) && resource) {
        ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(resource.As(&tex))) {
            D3D11_TEXTURE2D_DESC tdesc{};
            tex->GetDesc(&tdesc);
            if (!dxgi_->staging || dxgi_->staging_desc.Width != tdesc.Width ||
                dxgi_->staging_desc.Height != tdesc.Height || dxgi_->staging_desc.Format != tdesc.Format) {
                dxgi_->staging.Reset();
                D3D11_TEXTURE2D_DESC sdesc{};
                sdesc.Width = tdesc.Width;
                sdesc.Height = tdesc.Height;
                sdesc.MipLevels = 1;
                sdesc.ArraySize = 1;
                sdesc.Format = tdesc.Format;
                sdesc.SampleDesc.Count = 1;
                sdesc.Usage = D3D11_USAGE_STAGING;
                sdesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                if (FAILED(dxgi_->device->CreateTexture2D(&sdesc, nullptr, &dxgi_->staging)))
                    return dxgi_->has_latest ? (frame = dxgi_->latest, true) : false;
                dxgi_->staging_desc = sdesc;
            }

            dxgi_->context->CopyResource(dxgi_->staging.Get(), tex.Get());
            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(dxgi_->context->Map(dxgi_->staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
                struct UnmapGuard {
                    ID3D11DeviceContext* ctx;
                    ID3D11Texture2D* res;
                    ~UnmapGuard() { ctx->Unmap(res, 0); }
                } unmap{dxgi_->context.Get(), dxgi_->staging.Get()};

                const int w = static_cast<int>(tdesc.Width);
                const int h = static_cast<int>(tdesc.Height);
                const bool want_hdr = hdr10_.load();
                const auto& tables = hdr_tables();

                dxgi_->latest.width = w;
                dxgi_->latest.height = h;
                dxgi_->latest.format = want_hdr ? CaptureFormat::PqBgr10 : CaptureFormat::Rgba8;
                dxgi_->latest.rgba.resize(static_cast<size_t>(w) * h * 4u);
                width_ = w;
                height_ = h;

                const size_t src_bpp = (tdesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8u : 4u;
                const size_t row_bytes = static_cast<size_t>(w) * src_bpp;
                if (dxgi_->row_scratch.size() < row_bytes)
                    dxgi_->row_scratch.resize(row_bytes);

                bool converted = true;
                for (int y = 0; y < h; ++y) {
                    const auto* sptr = static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
                    uint8_t* drow = dxgi_->latest.rgba.data() + static_cast<size_t>(y) * w * 4u;

                    if (want_hdr && tdesc.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
                        std::memcpy(drow, sptr, static_cast<size_t>(w) * 4u);
                        continue;
                    }
                    // Stream sequentially out of write-combined staging memory into L1 cache first.
                    std::memcpy(dxgi_->row_scratch.data(), sptr, row_bytes);
                    const uint8_t* crow = dxgi_->row_scratch.data();

                    if (want_hdr) {
                        if (tdesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                            const auto* hrow = reinterpret_cast<const uint16_t*>(crow);
                            for (int x = 0; x < w; ++x) {
                                const float r = tables.fp16_to_nits10k[hrow[x * 4 + 0]];
                                const float g = tables.fp16_to_nits10k[hrow[x * 4 + 1]];
                                const float b = tables.fp16_to_nits10k[hrow[x * 4 + 2]];
                                const uint32_t packed = tables.bt709_nits10k_to_pq_bgr10(r, g, b);
                                std::memcpy(drow + x * 4, &packed, sizeof(packed));
                            }
                        } else if (tdesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || tdesc.Format == DXGI_FORMAT_B8G8R8X8_UNORM) {
                            for (int x = 0; x < w; ++x) {
                                const float b = tables.srgb8_to_nits10k[crow[x * 4 + 0]];
                                const float g = tables.srgb8_to_nits10k[crow[x * 4 + 1]];
                                const float r = tables.srgb8_to_nits10k[crow[x * 4 + 2]];
                                const uint32_t packed = tables.bt709_nits10k_to_pq_bgr10(r, g, b);
                                std::memcpy(drow + x * 4, &packed, sizeof(packed));
                            }
                        } else if (tdesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM) {
                            for (int x = 0; x < w; ++x) {
                                const float r = tables.srgb8_to_nits10k[crow[x * 4 + 0]];
                                const float g = tables.srgb8_to_nits10k[crow[x * 4 + 1]];
                                const float b = tables.srgb8_to_nits10k[crow[x * 4 + 2]];
                                const uint32_t packed = tables.bt709_nits10k_to_pq_bgr10(r, g, b);
                                std::memcpy(drow + x * 4, &packed, sizeof(packed));
                            }
                        } else {
                            converted = false;
                            break;
                        }
                    } else {
                        if (tdesc.Format == DXGI_FORMAT_B8G8R8A8_UNORM || tdesc.Format == DXGI_FORMAT_B8G8R8X8_UNORM) {
                            for (int x = 0; x < w; ++x) {
                                drow[x * 4 + 0] = crow[x * 4 + 2];
                                drow[x * 4 + 1] = crow[x * 4 + 1];
                                drow[x * 4 + 2] = crow[x * 4 + 0];
                                drow[x * 4 + 3] = 255;
                            }
                        } else if (tdesc.Format == DXGI_FORMAT_R8G8B8A8_UNORM) {
                            std::memcpy(drow, crow, static_cast<size_t>(w) * 4u);
                            for (int x = 0; x < w; ++x) drow[x * 4 + 3] = 255;
                        } else if (tdesc.Format == DXGI_FORMAT_R10G10B10A2_UNORM) {
                            for (int x = 0; x < w; ++x) {
                                uint32_t p = 0;
                                std::memcpy(&p, crow + x * 4, sizeof(p));
                                drow[x * 4 + 0] = static_cast<uint8_t>((p >> 2) & 0xFFu);
                                drow[x * 4 + 1] = static_cast<uint8_t>((p >> 12) & 0xFFu);
                                drow[x * 4 + 2] = static_cast<uint8_t>((p >> 22) & 0xFFu);
                                drow[x * 4 + 3] = 255;
                            }
                        } else if (tdesc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                            const auto* hrow = reinterpret_cast<const uint16_t*>(crow);
                            auto to_srgb = [&](uint16_t hv) {
                                const float lin = std::clamp(tables.fp16_to_nits10k[hv] * 125.0f, 0.0f, 1.0f);
                                return tables.linear_to_srgb8[static_cast<size_t>(lin * 4096.0f)];
                            };
                            for (int x = 0; x < w; ++x) {
                                drow[x * 4 + 0] = to_srgb(hrow[x * 4 + 0]);
                                drow[x * 4 + 1] = to_srgb(hrow[x * 4 + 1]);
                                drow[x * 4 + 2] = to_srgb(hrow[x * 4 + 2]);
                                drow[x * 4 + 3] = 255;
                            }
                        } else {
                            converted = false;
                            break;
                        }
                    }
                }
                if (converted)
                    dxgi_->has_latest = true;
            }
        }
    }

    if (!dxgi_->has_latest) return false;
    frame = dxgi_->latest;
    composite_dxgi_cursor(frame, dxgi_->ptr_visible, dxgi_->ptr_x, dxgi_->ptr_y,
                          dxgi_->ptr_info, dxgi_->ptr_shape);
    return true;
}

bool WindowsCapture::grab_gdi(CapturedFrame& frame) {
    if (!pixels_ || GetSystemMetrics(SM_CXSCREEN)!=width_ || GetSystemMetrics(SM_CYSCREEN)!=height_) {
        if (!init_gdi()) return false;
    }
    HDC screen=GetDC(nullptr);
    if (!screen) return false;
    const bool copied=BitBlt(memory_,0,0,width_,height_,screen,0,0,SRCCOPY|CAPTUREBLT);
    ReleaseDC(nullptr,screen);
    if (!copied) return false;
    CURSORINFO cursor{};
    cursor.cbSize = sizeof(CURSORINFO);
    if (GetCursorInfo(&cursor) && (cursor.flags&CURSOR_SHOWING)) {
        ICONINFO icon{};
        if (GetIconInfo(cursor.hCursor,&icon)) {
            DrawIconEx(memory_,cursor.ptScreenPos.x-icon.xHotspot,cursor.ptScreenPos.y-icon.yHotspot,
                       cursor.hCursor,0,0,0,nullptr,DI_NORMAL);
            if (icon.hbmMask) DeleteObject(icon.hbmMask);
            if (icon.hbmColor) DeleteObject(icon.hbmColor);
        }
    }
    GdiFlush();
    frame.width=width_;
    frame.height=height_;
    frame.format=CaptureFormat::Rgba8;
    frame.rgba.resize(size_t(width_)*height_*4);
    const auto* src=static_cast<const uint8_t*>(pixels_);
    for (size_t i=0;i<frame.rgba.size();i+=4) {
        frame.rgba[i]=src[i+2];
        frame.rgba[i+1]=src[i+1];
        frame.rgba[i+2]=src[i];
        frame.rgba[i+3]=255;
    }
    return true;
}

bool WindowsCapture::grab(CapturedFrame& frame) {
    if (dxgi_) {
        if (dxgi_->dupl) return grab_dxgi(frame);
        const uint64_t now = monotonic_ms();
        if (now >= dxgi_->next_retry_ms) {
            if (init_dxgi() && dxgi_ && dxgi_->has_latest) {
                frame = dxgi_->latest;
                composite_dxgi_cursor(frame, dxgi_->ptr_visible, dxgi_->ptr_x, dxgi_->ptr_y,
                                      dxgi_->ptr_info, dxgi_->ptr_shape);
                return true;
            }
            if (dxgi_) dxgi_->next_retry_ms = now + 250;
        }
        if (dxgi_ && dxgi_->has_latest) {
            frame = dxgi_->latest;
            return true;
        }
        if (hdr10_.load()) return false;
    }
    return grab_gdi(frame);
}

void WindowsInput::emit(Device device,uint16_t type,uint16_t code,int value) {
    INPUT event{};
    if (device==Device::Keyboard && type==EV_KEY) {
        event.type=INPUT_KEYBOARD;
        event.ki.wScan=code&255;
        event.ki.dwFlags=KEYEVENTF_SCANCODE | (code>255?KEYEVENTF_EXTENDEDKEY:0) | (value?0:KEYEVENTF_KEYUP);
    } else if (device==Device::Pointer) {
        if (type==EV_ABS) {
            if (code==ABS_X) x_=value;
            if (code==ABS_Y) y_=value;
            return;
        }
        if (type!=EV_SYN) return;
        event.mi.dx=x_;
        event.mi.dy=y_;
        event.mi.dwFlags=MOUSEEVENTF_MOVE|MOUSEEVENTF_ABSOLUTE;
    } else if (device==Device::Mouse && type==EV_REL) {
        if (code==REL_X || code==REL_Y) {
            event.mi.dwFlags=MOUSEEVENTF_MOVE;
            if (code==REL_X) event.mi.dx=value;
            else event.mi.dy=value;
        } else {
            event.mi.dwFlags=code==REL_WHEEL?MOUSEEVENTF_WHEEL:MOUSEEVENTF_HWHEEL;
            event.mi.mouseData=value*WHEEL_DELTA;
        }
    } else if (device==Device::Mouse && type==EV_KEY) {
        switch (code) {
        case BTN_LEFT: event.mi.dwFlags=value?MOUSEEVENTF_LEFTDOWN:MOUSEEVENTF_LEFTUP; break;
        case BTN_RIGHT: event.mi.dwFlags=value?MOUSEEVENTF_RIGHTDOWN:MOUSEEVENTF_RIGHTUP; break;
        case BTN_MIDDLE: event.mi.dwFlags=value?MOUSEEVENTF_MIDDLEDOWN:MOUSEEVENTF_MIDDLEUP; break;
        case BTN_SIDE: case BTN_EXTRA:
            event.mi.dwFlags=value?MOUSEEVENTF_XDOWN:MOUSEEVENTF_XUP;
            event.mi.mouseData=code==BTN_SIDE?XBUTTON1:XBUTTON2;
            break;
        default: return;
        }
    } else return;
    SendInput(1,&event,sizeof(event));
}

void capture_monitor(int channels,const std::atomic<bool>& running,const AudioConsumer& consume) {
    using Microsoft::WRL::ComPtr;
    if (FAILED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) return;
    struct Apartment { ~Apartment(){CoUninitialize();} } apartment;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> output;
    ComPtr<IAudioClient> audio;
    ComPtr<IAudioCaptureClient> capture;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices))) ||
        FAILED(devices->GetDefaultAudioEndpoint(eRender,eConsole,&output)) ||
        FAILED(output->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(audio.GetAddressOf())))) return;
    WAVEFORMATEX pcm{WAVE_FORMAT_PCM,WORD(channels),sample_rate,DWORD(sample_rate*channels*2),WORD(channels*2),16,0};
    const DWORD flags=AUDCLNT_STREAMFLAGS_LOOPBACK|AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    if (FAILED(audio->Initialize(AUDCLNT_SHAREMODE_SHARED,flags,1000000,0,&pcm,nullptr)) ||
        FAILED(audio->GetService(IID_PPV_ARGS(&capture))) || FAILED(audio->Start())) return;
    std::vector<int16_t> silence;
    while (running) {
        BYTE* data=nullptr;
        UINT32 frames=0;
        DWORD status=0;
        const HRESULT result=capture->GetBuffer(&data,&frames,&status,nullptr,nullptr);
        if (result==AUDCLNT_S_BUFFER_EMPTY) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            continue;
        }
        if (FAILED(result)) break;
        const auto samples=size_t(frames)*channels;
        if (status&AUDCLNT_BUFFERFLAGS_SILENT) {
            silence.resize(samples);
            consume(silence);
        } else consume({reinterpret_cast<const int16_t*>(data),samples});
        capture->ReleaseBuffer(frames);
    }
    audio->Stop();
}
}
