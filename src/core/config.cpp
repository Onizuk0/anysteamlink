#include "audio/audio.hpp"
#include "core/config.hpp"
#include "core/ui_language.hpp"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <unistd.h>
#endif
#include <cerrno>
#include <sys/stat.h>

extern "C" {
#include "crypto.h"
#include <mbedtls/constant_time.h>
}

namespace asl {
namespace {

std::string trim(const std::string& s) {
    auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

std::string to_hex(const uint8_t* p, size_t n) {
    static const char* h = "0123456789abcdef";
    std::string out(n * 2, '0');
    for (size_t i = 0; i < n; ++i) { out[i * 2] = h[p[i] >> 4]; out[i * 2 + 1] = h[p[i] & 0xF]; }
    return out;
}

bool from_hex(const std::string& s, uint8_t* out, size_t n) {
    if (s.size() != n * 2 || s.find_first_not_of("0123456789ABCDEFabcdef") != std::string::npos) return false;
    for (size_t i = 0; i < n; ++i) {
        unsigned v = 0;
        if (std::sscanf(s.c_str() + i * 2, "%2x", &v) != 1) return false;
        out[i] = static_cast<uint8_t>(v);
    }
    return true;
}

std::string clean_field(std::string s) {
    for (char& c : s) if (c == '|' || c == '\n' || c == '\r') c = ' ';
    return trim(s);
}

bool pin_digest(const std::array<uint8_t, 16>& salt, const std::string& pin, std::array<uint8_t, 32>& out) {
    std::vector<uint8_t> input(salt.begin(), salt.end());
    input.insert(input.end(), pin.begin(), pin.end());
    return IHS_CryptoSHA256(input.data(), input.size(), out.data()) == 0;
}

} // namespace

void HostConfig::ensure_defaults() {
    if (host_name.empty()) {
        char buf[128]{};
        if (gethostname(buf, sizeof(buf) - 1) == 0 && buf[0]) host_name = std::string(buf) + " (ASL)";
        else host_name = "AnySteamLink-PC";
    }
    if (host_client_id == 0) {
        std::random_device rd;
        host_client_id = (static_cast<uint64_t>(rd()) << 32) | rd();
        if (host_client_id == 0) host_client_id = 0x41534C484F535431ULL;
    }
    bool has_desktop = false;
    for (const auto& a : apps) if (a.is_desktop) { has_desktop = true; break; }
    if (!has_desktop) {
        apps.insert(apps.begin(), AppEntry{"desktop", "Desktop", "", "", true, "", ""});
    }
}

const PairedClient* HostConfig::find_client(uint64_t id) const {
    for (const auto& c : paired_clients) if (c.device_id == id) return &c;
    return nullptr;
}

void HostConfig::upsert_client(const PairedClient& c) {
    for (auto& e : paired_clients) {
        if (e.device_id == c.device_id) { e = c; return; }
    }
    paired_clients.push_back(c);
}

bool HostConfig::valid_stream_pin(const std::string& pin) {
    return pin.size() >= 4 && pin.size() <= 8 && pin.find_first_not_of("0123456789") == std::string::npos;
}

bool HostConfig::set_stream_pin(const std::string& pin) {
    if (pin.empty()) {
        stream_pin_enabled = false;
        stream_pin_salt = {};
        stream_pin_hash = {};
        return true;
    }
    std::array<uint8_t, 16> salt{};
    std::array<uint8_t, 32> hash{};
    if (!valid_stream_pin(pin) || IHS_CryptoRandomBytes(salt.data(), salt.size()) != 0 ||
        !pin_digest(salt, pin, hash))
        return false;
    stream_pin_salt = salt;
    stream_pin_hash = hash;
    stream_pin_enabled = true;
    return true;
}

bool HostConfig::stream_pin_matches(const std::string& pin) const {
    std::array<uint8_t, 32> hash{};
    return stream_pin_enabled && valid_stream_pin(pin) && pin_digest(stream_pin_salt, pin, hash) &&
           mbedtls_ct_memcmp(hash.data(), stream_pin_hash.data(), hash.size()) == 0;
}

bool HostConfig::load(const std::string& path, bool* generated_id) {
    std::ifstream in(std::filesystem::u8path(path));
    if (!in.is_open()) { ensure_defaults(); return false; }
    apps.clear();
    paired_clients.clear();
    stream_pin_enabled = false;
    stream_pin_salt = {};
    stream_pin_hash = {};
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = trim(line.substr(0, eq)), v = trim(line.substr(eq + 1));
        if (k == "host_name") host_name = v;
        else if (k == "ui_language") ui_language = ui_languages[ui_language_index(v)].code;
        else if (k == "light_theme") light_theme = (v == "1");
        else if (k == "onboarding_done") onboarding_done = (v == "1");
        else if (k == "host_client_id") try { host_client_id = std::stoull(v); } catch (...) {}
        else if (k == "host_steam_id") try { host_steam_id = std::stoull(v); } catch (...) {}
        else if (k == "codec") try { codec = static_cast<CodecPref>(std::clamp(std::stoi(v), 0, 4)); } catch (...) {}
        else if (k == "allow_h264") allow_h264 = (v == "1");
        else if (k == "allow_hevc") allow_hevc = (v == "1");
        else if (k == "allow_av1") allow_av1 = (v == "1");
        else if (k == "allow_pyrowave") allow_pyrowave = (v == "1");
        else if (k == "hardware_encoding") encoder.hardware = (v == "1");
        else if (k == "yuv444") encoder.yuv444 = (v == "1");
        else if (k == "software_threads") try { encoder.software_threads = std::clamp(std::stoi(v), 0, 64); } catch (...) {}
        else if (k == "max_width") try { max_width = std::clamp(std::stoi(v), 0, 7680); } catch (...) {}
        else if (k == "max_height") try { max_height = std::clamp(std::stoi(v), 0, 4320); } catch (...) {}
        else if (k == "max_fps") try { max_fps = std::clamp(std::stoi(v), 0, 120); } catch (...) {}
        else if (k == "prioritize_network_traffic") prioritize_network_traffic = (v == "1");
        else if (k == "low_latency_networking") low_latency_networking = (v == "1");
        else if (k == "auto_bitrate") auto_bitrate = (v == "1");
        else if (k == "max_bitrate_kbps") try { max_bitrate_kbps = std::clamp(std::stoi(v), 2000, 500000); } catch (...) {}
        else if (k == "min_bitrate_kbps") try { min_bitrate_kbps = std::clamp(std::stoi(v), 1000, 50000); } catch (...) {}
        else if (k == "quality") try { quality = v == "-1" ? EncodeQuality::Auto : static_cast<EncodeQuality>(std::clamp(std::stoi(v), 1, 3)); } catch (...) {}
        else if (k == "latency") try { latency = static_cast<LatencyMode>(std::clamp(std::stoi(v), 0, 2)); } catch (...) {}
        else if (k == "show_overlay") show_overlay = (v == "1");
        else if (k == "audio_channels") try { audio_channels = audio_channel_limit(std::stoi(v)); } catch (...) {}
        else if (k == "allow_hdr") allow_hdr = (v == "1");
        else if (k == "use_nvfbc") use_nvfbc = (v == "1");
        else if (k == "microphone_sink") microphone_sink = v;
        else if (k == "allow_input") allow_input = (v == "1");
        else if (k == "allow_gamepad") allow_gamepad = (v == "1");
        else if (k == "portal_restore_token") portal_restore_token = v;
        else if (k == "stream_pin") {
            // salt:hash. A malformed entry must not silently disable protection.
            auto colon = v.find(':');
            stream_pin_enabled = colon != std::string::npos &&
                from_hex(v.substr(0, colon), stream_pin_salt.data(), stream_pin_salt.size()) &&
                from_hex(v.substr(colon + 1), stream_pin_hash.data(), stream_pin_hash.size());
            if (!v.empty() && !stream_pin_enabled) {
                std::fprintf(stderr, "Invalid stream_pin in %s. Remove the line to disable the PIN.\n", path.c_str());
                return false;
            }
        }
        else if (k == "profile") {
            std::stringstream fields(v);
            AppEntry entry;
            std::string desktop;
            std::getline(fields, desktop, '|');
            entry.is_desktop = desktop == "1";
            std::string* values[] = {&entry.id, &entry.name, &entry.command, &entry.workdir,
                                     &entry.image, &entry.stop_command};
            bool valid = true;
            for (auto* value : values) {
                std::string hex;
                std::getline(fields, hex, '|');
                value->resize(hex.size() / 2);
                valid &= from_hex(hex, reinterpret_cast<uint8_t*>(value->data()), value->size()) &&
                         value->find('\0') == std::string::npos;
            }
            if (valid && !entry.id.empty() && !entry.name.empty())
                apps.push_back(std::move(entry));
        }
        else if (k == "app") {
            std::stringstream ss(v); AppEntry a; std::string d;
            std::getline(ss, a.id, '|'); std::getline(ss, a.name, '|');
            std::getline(ss, a.command, '|'); std::getline(ss, a.workdir, '|'); std::getline(ss, d, '|');
            a.is_desktop = (d == "1");
            if (!a.id.empty() && !a.name.empty()) apps.push_back(std::move(a));
        } else if (k == "client") {
            std::stringstream ss(v); std::string sid, nm, hex;
            std::getline(ss, sid, '|'); std::getline(ss, nm, '|'); std::getline(ss, hex, '|');
            PairedClient pc;
            try { pc.device_id = std::stoull(sid); } catch (...) { pc.device_id = 0; }
            pc.name = nm;
            if (pc.device_id != 0 && from_hex(hex, pc.secret.data(), pc.secret.size())) {
                paired_clients.push_back(pc);
            }
        }
    }
    if (in.bad()) return false;
    min_bitrate_kbps = std::min(min_bitrate_kbps, max_bitrate_kbps);
    if (generated_id) *generated_id = host_client_id == 0;
    ensure_defaults();
    return true;
}

bool HostConfig::save(const std::string& path) const {
    const auto p=std::filesystem::u8path(path);
    if (p.has_parent_path()) { std::error_code ec; std::filesystem::create_directories(p.parent_path(), ec); }
    // These fields are stored as plain INI values, unlike hex-encoded profiles.
    for (const auto* value : {&host_name, &microphone_sink, &portal_restore_token})
        if (value->find_first_of("\r\n\0", 0, 3) != std::string::npos) return false;
    std::ostringstream out;
    out << "host_name=" << host_name << "\n"
        << "ui_language=" << ui_languages[ui_language_index(ui_language)].code << "\n"
        << "light_theme=" << light_theme << "\n"
        << "onboarding_done=" << onboarding_done << "\n"
        << "host_client_id=" << host_client_id << "\n"
        << "host_steam_id=" << host_steam_id << "\n"
        << "codec=" << static_cast<int>(codec) << "\n"
        << "allow_h264=" << (allow_h264 ? 1 : 0) << "\n"
        << "allow_hevc=" << (allow_hevc ? 1 : 0) << "\n"
        << "allow_av1=" << (allow_av1 ? 1 : 0) << "\n"
        << "allow_pyrowave=" << (allow_pyrowave ? 1 : 0) << "\n"
        << "hardware_encoding=" << encoder.hardware << "\n"
        << "yuv444=" << (encoder.yuv444 ? 1 : 0) << "\n"
        << "software_threads=" << encoder.software_threads << "\n"
        << "max_width=" << max_width << "\n"
        << "max_height=" << max_height << "\n"
        << "max_fps=" << max_fps << "\n"
        << "prioritize_network_traffic=" << (prioritize_network_traffic ? 1 : 0) << "\n"
        << "low_latency_networking=" << (low_latency_networking ? 1 : 0) << "\n"
        << "auto_bitrate=" << (auto_bitrate ? 1 : 0) << "\n"
        << "max_bitrate_kbps=" << max_bitrate_kbps << "\n"
        << "min_bitrate_kbps=" << min_bitrate_kbps << "\n"
        << "quality=" << static_cast<int>(quality) << "\n"
        << "latency=" << static_cast<int>(latency) << "\n"
        << "show_overlay=" << (show_overlay ? 1 : 0) << "\n"
        << "audio_channels=" << audio_channels << "\n"
        << "allow_hdr=" << allow_hdr << "\n"
        << "use_nvfbc=" << use_nvfbc << "\n"
        << "microphone_sink=" << microphone_sink << "\n"
        << "allow_input=" << allow_input << "\n"
        << "allow_gamepad=" << allow_gamepad << "\n"
        << "portal_restore_token=" << portal_restore_token << "\n";
    if (stream_pin_enabled)
        out << "stream_pin=" << to_hex(stream_pin_salt.data(), stream_pin_salt.size()) << ":"
            << to_hex(stream_pin_hash.data(), stream_pin_hash.size()) << "\n";
    for (const auto& a : apps) {
        out << "profile=" << a.is_desktop;
        for (const auto* value : {&a.id, &a.name, &a.command, &a.workdir, &a.image, &a.stop_command})
            out << '|' << to_hex(reinterpret_cast<const uint8_t*>(value->data()), value->size());
        out << "\n";
    }
    for (const auto& c : paired_clients) {
        out << "client=" << c.device_id << "|" << clean_field(c.name) << "|"
            << to_hex(c.secret.data(), c.secret.size()) << "\n";
    }
    if (!out.good()) return false;
#ifndef _WIN32
    // Keys and the portal token must never appear in a world-readable file.
    std::string tmp = path + ".XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd < 0) return false;
    const std::string bytes = out.str();
    size_t offset = 0;
    while (offset < bytes.size()) {
        ssize_t n = write(fd, bytes.data() + offset, bytes.size() - offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        offset += static_cast<size_t>(n);
    }
    bool ok = offset == bytes.size() && fsync(fd) == 0;
    if (close(fd) != 0) ok = false;
    if (ok && std::rename(tmp.c_str(), path.c_str()) == 0) return true;
    std::remove(tmp.c_str());
    return false;
#else
    const auto destination=std::filesystem::u8path(path);
    wchar_t temp[MAX_PATH]{};
    if (!GetTempFileNameW(destination.parent_path().c_str(),L"asl",0,temp)) return false;
    std::ofstream file(std::filesystem::path(temp),std::ios::binary);
    file << out.str();
    file.close();
    if (file && MoveFileExW(temp,destination.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(temp);
    return false;
#endif

}

} // namespace asl
