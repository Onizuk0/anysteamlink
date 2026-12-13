#include "video/pipeline.hpp"
#include <array>
#include <cmath>

namespace asl {
void tone_map_to_sdr(CapturedFrame& frame) {
    if (frame.format == CaptureFormat::Rgba8) return;
    // Decode ST 2084 to linear light, in units of 100 nits.
    static const auto pq = [] {
        std::array<float, 1024> table{};
        for (size_t i = 0; i < table.size(); ++i) {
            const double x = std::pow(i / 1023.0, 32.0 / 2523.0);
            table[i] = 100.0 * std::pow(std::max(0.0, x - 3424.0 / 4096.0) /
                (2413.0 / 128.0 - (2392.0 / 128.0) * x), 16384.0 / 2610.0);
        }
        return table;
    }();
    static const auto srgb = [] {
        std::array<uint8_t, 4097> table{};
        for (size_t i = 0; i < table.size(); ++i) {
            const double x = i / 4096.0;
            const double y = x <= 0.0031308 ? 12.92 * x : 1.055 * std::pow(x, 1.0 / 2.4) - 0.055;
            table[i] = std::lround(y * 255);
        }
        return table;
    }();
    for (size_t i = 0; i + 3 < frame.rgba.size(); i += 4) {
        auto* pixel = frame.rgba.data() + i;
        const uint32_t packed = pixel[0] | (uint32_t(pixel[1]) << 8) |
                                (uint32_t(pixel[2]) << 16) | (uint32_t(pixel[3]) << 24);
        float r = pq[(packed >> 20) & 1023], g = pq[(packed >> 10) & 1023], b = pq[packed & 1023];
        if (frame.format == CaptureFormat::PqBgr10) std::swap(r, b);
        const float luminance = 0.2627f * r + 0.6780f * g + 0.0593f * b;
        const float scale = 1.f / (1.f + luminance);
        auto to_srgb = [&](float x) { return srgb[size_t(std::clamp(x * scale, 0.f, 1.f) * 4096)]; };
        // Linear BT.2020 to linear BT.709.
        pixel[0] = to_srgb( 1.6605f * r - 0.5876f * g - 0.0728f * b);
        pixel[1] = to_srgb(-0.1246f * r + 1.1329f * g - 0.0083f * b);
        pixel[2] = to_srgb(-0.0182f * r - 0.1006f * g + 1.1187f * b);
        pixel[3] = 255;
    }
    frame.format = CaptureFormat::Rgba8;
}
}
