#include "protocol/auth.hpp"
#include "core/config.hpp"
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
extern "C" {
#include "crypto.h"
#include <mbedtls/md.h>
}

#define CHECK(expr)                                                                                               \
    do {                                                                                                          \
        if (!(expr)) {                                                                                            \
            std::fprintf(stderr, "Failed at %d: %s\n", __LINE__, #expr);                                          \
            return 1;                                                                                             \
        }                                                                                                         \
    } while (false)

int main() {
    asl::Key key{};
    CHECK(IHS_CryptoRandomBytes(key.data(), key.size()) == 0);
    const uint8_t id[] = {51, 1, 0, 0, 0, 0, 0, 0};
    uint8_t token[32];
    size_t size = sizeof token;
    CHECK(IHS_CryptoSymmetricEncrypt(id, 8, key.data(), 32, token, &size) == 0);
    CHECK(asl::valid_device_token(key, 307, token));
    CHECK(!asl::valid_device_token(key, 306, token));
    CHECK(!asl::valid_device_token(key, 307, {}));
    CHECK(!asl::valid_device_token({}, 307, token));

    const uint8_t label[] = "Steam In-Home Streaming";
    CHECK(!mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key.data(), 32, label, sizeof(label) - 1,
                           token));
    CHECK(asl::valid_session_token(key, token));
    token[1] ^= 1;
    CHECK(!asl::valid_session_token(key, token));
    CHECK(!asl::valid_session_token(key, {}));

    uint8_t data[9] = {3, 0, 0, 0, 0, 0, 0, 0, 42};
    uint8_t wire[32];
    CHECK(!mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_MD5), key.data(), 32, data, sizeof data, wire));
    size = 16;
    CHECK(!IHS_CryptoSymmetricEncryptWithIV(data, sizeof data, wire, 16, key.data(), 32, false, wire + 16, &size));
    std::vector<uint8_t> plain;
    CHECK(asl::open_control(key, 3, wire, plain));
    CHECK(plain.size() == 9 && plain.back() == 42);
    CHECK(!asl::open_control(key, 4, wire, plain));
    wire[0] ^= 1;
    CHECK(!asl::open_control(key, 3, wire, plain));
    CHECK(!asl::open_control(key, 3, {}, plain));

    // Connection PIN: encrypted with the pairing secret, like ihslib does.
    const char typed[] = "4321";
    uint8_t pin_wire[48];
    size = sizeof pin_wire;
    CHECK(IHS_CryptoSymmetricEncrypt(reinterpret_cast<const uint8_t*>(typed), 4, key.data(), 32, pin_wire, &size) == 0);
    std::string pin;
    CHECK(asl::open_stream_pin(key, {pin_wire, size}, pin) && pin == "4321");
    asl::Key other = key;
    other[0] ^= 1;
    CHECK(!asl::open_stream_pin(other, {pin_wire, size}, pin) || pin != "4321");
    CHECK(!asl::open_stream_pin(key, {}, pin) && pin.empty());
    CHECK(asl::HostConfig::valid_stream_pin("1234") && asl::HostConfig::valid_stream_pin("12345678"));
    CHECK(!asl::HostConfig::valid_stream_pin("123") && !asl::HostConfig::valid_stream_pin("123456789"));
    CHECK(!asl::HostConfig::valid_stream_pin("12a4"));

    char dir[] = "/tmp/asl-config-XXXXXX";
    CHECK(mkdtemp(dir));
    std::string path = std::string(dir) + "/host.ini";
    asl::HostConfig cfg;
    cfg.ensure_defaults();
    CHECK(cfg.discovery_port == 27047);
    cfg.upsert_client({307, "Switch", key});
    CHECK(!cfg.stream_pin_matches("4321"));
    CHECK(!cfg.set_stream_pin("12") && !cfg.stream_pin_enabled);
    CHECK(cfg.set_stream_pin("4321") && cfg.stream_pin_matches("4321") && !cfg.stream_pin_matches("4322"));
    cfg.allow_gamepad = false;
    cfg.max_bitrate_kbps = 2000;
    cfg.min_bitrate_kbps = 4000;
    CHECK(cfg.save(path));
    cfg.portal_restore_token = "invalid\nallow_input=1";
    CHECK(!cfg.save(path));
    struct stat st{};
    CHECK(stat(path.c_str(), &st) == 0 && (st.st_mode & 0777) == 0600);
    asl::HostConfig loaded;
    CHECK(loaded.load(path));
    CHECK(loaded.host_client_id == cfg.host_client_id);
    CHECK(!loaded.allow_gamepad && loaded.allow_input);
    CHECK(loaded.min_bitrate_kbps == 2000 && loaded.portal_restore_token.empty());
    CHECK(loaded.find_client(307) && loaded.find_client(307)->secret == key);
    CHECK(loaded.stream_pin_matches("4321") && !loaded.stream_pin_matches("1234"));
    CHECK(loaded.set_stream_pin("") && !loaded.stream_pin_enabled);
    CHECK(loaded.save(path));
    asl::HostConfig cleared;
    CHECK(cleared.load(path) && !cleared.stream_pin_enabled);
    {
        FILE* f = std::fopen(path.c_str(), "a");
        CHECK(f && std::fputs("stream_pin=broken\n", f) >= 0 && std::fclose(f) == 0);
    }
    asl::HostConfig broken;
    CHECK(!broken.load(path)); // fail closed, never drop the PIN silently
    CHECK(loaded.save(path));
    std::filesystem::remove_all(dir);
}
