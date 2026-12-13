#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define IHS_CRYPTO_AES_BLOCK_SIZE 16
#define IHS_CRYPTO_SHA256_SIZE 32
#define IHS_CRYPTO_X25519_KEY_SIZE 32

int IHS_CryptoSymmetricEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen);
int IHS_CryptoSymmetricEncryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, bool withIV, uint8_t *out, size_t *outLen);
int IHS_CryptoSymmetricDecrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                               size_t *outLen);
int IHS_CryptoSymmetricDecryptWithIV(const uint8_t *in, size_t inLen, const uint8_t *iv, size_t ivLen,
                                     const uint8_t *key, size_t keyLen, uint8_t *out, size_t *outLen);
int IHS_CryptoRSAEncrypt(const uint8_t *in, size_t inLen, const uint8_t *key, size_t keyLen, uint8_t *out,
                         size_t *outLen);

uint32_t IHS_CryptoRandomUInt32(void);
int IHS_CryptoRandomBytes(uint8_t *out, size_t len);
int IHS_CryptoSHA256(const uint8_t *in, size_t inLen, uint8_t out[IHS_CRYPTO_SHA256_SIZE]);
int IHS_CryptoX25519PublicKey(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                              uint8_t publicKey[IHS_CRYPTO_X25519_KEY_SIZE]);
int IHS_CryptoKeyExchange(const uint8_t privateKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          const uint8_t peerPublicKey[IHS_CRYPTO_X25519_KEY_SIZE],
                          uint8_t secret[IHS_CRYPTO_SHA256_SIZE]);
