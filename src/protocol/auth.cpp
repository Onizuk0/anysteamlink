#include "protocol/auth.hpp"
extern "C" {
#include "crypto.h"
#include <mbedtls/constant_time.h>
#include <mbedtls/md.h>
#include <mbedtls/platform_util.h>
}

namespace asl {
namespace {
bool verify_mac(mbedtls_md_type_t type, Bytes key, Bytes data, Bytes mac) {
    const auto* md = mbedtls_md_info_from_type(type);
    uint8_t hash[MBEDTLS_MD_MAX_SIZE];
    return md && mbedtls_md_get_size(md) == mac.size() &&
           mbedtls_md_hmac(md, key.data(), key.size(), data.data(), data.size(), hash) == 0 &&
           mbedtls_ct_memcmp(hash, mac.data(), mac.size()) == 0;
}

uint64_t read_le64(const uint8_t* p) {
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i)
        value |= uint64_t(p[i]) << (8 * i);
    return value;
}
} // namespace

bool valid_device_token(const Key& secret, uint64_t id, Bytes token) {
    uint8_t plain[16]{};
    size_t len = sizeof plain;
    return id && token.size() == 32 &&
           IHS_CryptoSymmetricDecrypt(token.data(), token.size(), secret.data(), secret.size(), plain, &len) ==
               0 &&
           len == 8 && read_le64(plain) == id;
}

bool valid_device_proof(const Key& secret, const Key& challenge, Bytes response) {
    uint8_t plain[48]{};
    size_t len = sizeof plain;
    return response.size() == 64 &&
           IHS_CryptoSymmetricDecrypt(response.data(), response.size(), secret.data(), secret.size(),
                                      plain, &len) == 0 &&
           len == challenge.size() && mbedtls_ct_memcmp(plain, challenge.data(), len) == 0;
}

bool valid_session_token(Bytes key, Bytes token) {
    static constexpr uint8_t label[] = "Steam In-Home Streaming";
    if (key.size() != 16 && key.size() != 32) return false;
    return verify_mac(MBEDTLS_MD_SHA256, key, {label, sizeof(label) - 1}, token);
}

bool open_control(Bytes key, uint64_t expected, Bytes wire, std::vector<uint8_t>& plain) {
    if (key.size() != 16 && key.size() != 32) return false;
    if (wire.size() < 32 || wire.size() % 16 != 0)
        return false;
    size_t len = wire.size() - 16;
    plain.resize(len);
    if (IHS_CryptoSymmetricDecryptWithIV(wire.data() + 16, len, wire.data(), 16, key.data(), key.size(),
                                         plain.data(), &len) != 0 ||
        len < 8)
        return false;
    plain.resize(len);
    return verify_mac(MBEDTLS_MD_MD5, key, plain, wire.first(16)) && read_le64(plain.data()) == expected;
}

bool open_stream_pin(const Key& secret, Bytes wire, std::string& pin) {
    pin.clear();
    // IV block plus at most four padded blocks. Longer values are never valid PINs.
    if (wire.size() < 32 || wire.size() > 80 || wire.size() % 16 != 0) return false;
    uint8_t plain[80]{};
    size_t len = sizeof plain;
    if (IHS_CryptoSymmetricDecrypt(wire.data(), wire.size(), secret.data(), secret.size(), plain, &len) != 0)
        return false;
    pin.assign(reinterpret_cast<const char*>(plain), len);
    mbedtls_platform_zeroize(plain, sizeof plain);
    return true;
}
} // namespace asl
