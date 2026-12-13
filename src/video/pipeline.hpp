#pragma once
#include "core/config.hpp"
#include <cstdint>
#include <algorithm>
#include <vector>

namespace asl {

enum class CaptureFormat { Rgba8, PqRgb10, PqBgr10 };

struct CapturedFrame {
    int width = 0, height = 0;
    uint64_t pts_us = 0;
    CaptureFormat format = CaptureFormat::Rgba8;
    std::vector<uint8_t> rgba; // На Этапе 3 расширим до zero-copy DMA-BUF / DXGI
};

void tone_map_to_sdr(CapturedFrame& frame);

// Visible image inside the encoded frame. 4:2:0 requires even origins and sizes.
struct Viewport {
    uint16_t x, y, width, height;

    static Viewport fit(int source_w, int source_h, int w, int h) {
        int image_w = std::clamp<int64_t>(int64_t(h) * source_w / source_h, 2, w) & ~1;
        int image_h = std::clamp<int64_t>(int64_t(w) * source_h / source_w, 2, h) & ~1;
        return {uint16_t(((w - image_w) / 2) & ~1), uint16_t(((h - image_h) / 2) & ~1),
                uint16_t(image_w), uint16_t(image_h)};
    }

    float source_x(float nx, int frame_w) const { return std::clamp((nx * frame_w - x) / width, 0.f, 1.f); }
    float source_y(float ny, int frame_h) const { return std::clamp((ny * frame_h - y) / height, 0.f, 1.f); }
};

struct EncodedPacket {
    Viewport viewport{};
    uint64_t pts_us = 0;
    bool is_keyframe = false;
    std::vector<uint8_t> annexb;
    // Optional packet slices (offset, size) inside annexb, used by PyroWave.
    std::vector<std::pair<size_t, size_t>> packets;
    size_t critical_packets = 1;
};

// Интерфейс захвата (Этап 3: Linux PipeWire Portal + X11 SHM; Этап 4: Windows DXGI)
class IScreenCapture {
public:
    virtual ~IScreenCapture() = default;
    virtual bool init(int max_w, int max_h, int fps) = 0;
    virtual bool grab(CapturedFrame& out) = 0;
    virtual void shutdown() = 0;
    virtual bool is_alive() const { return true; }
    virtual bool failed() const { return false; }
    virtual void set_hdr_allowed(bool) {}
    virtual bool hdr10() const { return false; }
};

// Интерфейс аппаратного энкодера (NVENC / VAAPI / AMF / QSV / x264)
class IVideoEncoder {
public:
    virtual ~IVideoEncoder() = default;
    virtual bool init(CodecPref codec, int w, int h, FrameRate fps, int bitrate_kbps,
                      EncodeQuality q, LatencyMode lat, const EncoderOptions& options) = 0;
    virtual bool set_bitrate(int kbps) = 0; // Динамический ABR на стороне хоста
    virtual void request_keyframe() = 0;
    virtual bool encode(const CapturedFrame& in, EncodedPacket& out) = 0;
    virtual void shutdown() = 0;
    virtual const std::string& encoder_name() const = 0;
};

} // namespace asl
