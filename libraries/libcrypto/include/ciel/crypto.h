#pragma once
#include <stddef.h>
#include <stdint.h>

enum { CIEL_CRYPTO_AESNI = 1, CIEL_CRYPTO_PCLMUL = 2, CIEL_CRYPTO_SHANI = 4 };
unsigned ciel_crypto_features(void);

/* Zero on success, negative Ciel error with output untouched on failure. */
int ciel_random_bytes(void *out, size_t length);
int ciel_random_uniform(uint32_t upper_exclusive, uint32_t *out);
int ciel_sha256(const void *data, size_t length, uint8_t out[32]);
int ciel_hmac_sha256(const void *key, size_t key_length, const void *data,
                     size_t length, uint8_t out[32]);

/* Compare fixed-length values without exiting on the first mismatch. */
int ciel_crypto_equal(const void *a, const void *b, size_t length);
void ciel_secret_clear(void *data, size_t length);
