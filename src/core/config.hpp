#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace asl {

enum class CodecPref { Auto = 0, H264 = 1, HEVC = 2, AV1 = 3, Pyrowave = 4 };
enum class EncodeQuality { Auto = -1, Fast = 1, Balanced = 2, Beautiful = 3 };
enum class LatencyMode { Balanced = 0, Low = 1, UltraLow = 2 };

struct AppEntry {
    std::string id;
    std::string name;
    std::string command;
    std::string workdir;
    bool is_desktop = false;
    std::string image;
    std::string stop_command;
};

struct PairedClient {
    uint64_t device_id = 0;
    std::string name;
    std::array<uint8_t, 32> secret{};
};

struct FrameRate { int num = 60, den = 1; };

struct EncoderOptions {
    bool hardware = true;
    int software_threads = 0;
    bool nvidia = true, intel = true, amd = true;
    bool yuv444 = false;
    bool hdr10 = false;
};

struct VideoSettings {
    EncoderOptions encoder;
    int max_width = 0, max_height = 0, max_fps = 0;
    CodecPref codec = CodecPref::Auto;
    bool allow_h264 = true;
    bool allow_hevc = true;
    bool allow_av1 = true;
    bool allow_pyrowave = false;

    bool prioritize_network_traffic = false, low_latency_networking = true;
    bool auto_bitrate = true;
    int max_bitrate_kbps = 50000;
    int min_bitrate_kbps = 4000;
    EncodeQuality quality = EncodeQuality::Auto;
    LatencyMode latency = LatencyMode::Low;
    bool show_overlay = false;

    bool ffmpeg_enabled() const { return allow_h264 || allow_hevc || allow_av1; }
    bool pyrowave_enabled() const { return allow_pyrowave && encoder.hardware; }
    bool hdr_codec_enabled() const { return allow_hevc || allow_av1; }
    EncoderOptions options_for(CodecPref selected) const {
        auto options = encoder;
        options.yuv444 &= selected == CodecPref::Pyrowave && pyrowave_enabled();
        return options;
    }
};

struct HostConfig : VideoSettings {
    std::string host_name;
    std::string ui_language = "en";
    bool light_theme = false;
    bool onboarding_done = false;
    uint64_t host_client_id = 0;
    uint64_t host_steam_id = 76561198000000001ULL;
    uint16_t discovery_port = 27047;
    // These ports are runtime choices only. Never reserve 27031 alongside Steam.
    uint16_t stream_port() const { return discovery_port == 27036 ? 27031 : 27048; }

    int audio_channels = 2;
    std::string microphone_sink;
    bool use_nvfbc = false;
    bool allow_hdr = true;
    bool allow_input = true;
    bool allow_gamepad = true;
    std::string portal_restore_token; // Только через настройки ПК

    // Optional connection PIN, requested by Steam Link before each stream.
    // Only a salted SHA-256 digest is kept.
    bool stream_pin_enabled = false;
    std::array<uint8_t, 16> stream_pin_salt{};
    std::array<uint8_t, 32> stream_pin_hash{};
    static bool valid_stream_pin(const std::string& pin); // 4-8 digits
    bool set_stream_pin(const std::string& pin);          // empty disables
    bool stream_pin_matches(const std::string& pin) const;

    std::vector<AppEntry> apps;
    std::vector<PairedClient> paired_clients;

    void ensure_defaults();
    bool load(const std::string& path, bool* generated_id = nullptr);
    bool save(const std::string& path) const;
    const PairedClient* find_client(uint64_t device_id) const;
    void upsert_client(const PairedClient& c);
};

} // namespace asl
