#pragma once
#include <stddef.h>
#include <stdint.h>
#include <ciel/tpm.h>

enum { CIEL_CRYPTO_AESNI = 1, CIEL_CRYPTO_PCLMUL = 2, CIEL_CRYPTO_SHANI = 4 };
unsigned ciel_crypto_features(void);

/* TPM2 FIFO with a trusted bus: use an independent random authorization,
 * not a password. Keep it separate from the opaque wrapped key. */
int ciel_tpm_seal(const uint8_t auth[32], const uint8_t key[32], ciel_sealed_key_t *out);
int ciel_tpm_unseal(const uint8_t auth[32], const ciel_sealed_key_t *blob, uint8_t out[32]);

/* Zero on success, negative Ciel error with output untouched on failure. */
int ciel_random_bytes(void *out, size_t length);
int ciel_random_uniform(uint32_t upper_exclusive, uint32_t *out);
int ciel_sha256(const void *data, size_t length, uint8_t out[32]);
int ciel_hmac_sha256(const void *key, size_t key_length, const void *data,
                     size_t length, uint8_t out[32]);
int ciel_hkdf_sha256(const void *key, size_t key_len, const void *salt, size_t salt_len,
                     const void *info, size_t info_len, void *out, size_t length);
int ciel_pbkdf2_sha256(const void *password, size_t password_len, const void *salt,
                       size_t salt_len, uint32_t iterations, void *out, size_t length);

/* In place, separate buffers for key, nonce, AAD and tag. Never repeat a
 * nonce under one key. An authentication failure clears the data buffer. */
enum { CIEL_AES_256_GCM = 1, CIEL_CHACHA20_POLY1305 = 2 };
int ciel_aead_seal(unsigned algorithm, const uint8_t key[32], const uint8_t nonce[12],
                   const void *aad, size_t aad_len, void *data, size_t length, uint8_t tag[16]);
int ciel_aead_open(unsigned algorithm, const uint8_t key[32], const uint8_t nonce[12],
                   const void *aad, size_t aad_len, void *data, size_t length, const uint8_t tag[16]);

/* Compare fixed-length values without exiting on the first mismatch. */
int ciel_crypto_equal(const void *a, const void *b, size_t length);
void ciel_secret_clear(void *data, size_t length);
