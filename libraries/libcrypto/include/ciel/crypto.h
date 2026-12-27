#pragma once
#include <stddef.h>
#include <stdint.h>
#include <ciel/tpm.h>

enum { CIEL_CRYPTO_AESNI = 1, CIEL_CRYPTO_PCLMUL = 2, CIEL_CRYPTO_SHANI = 4 };
unsigned ciel_crypto_features(void);

/* TPM2 FIFO or CRB with a trusted bus: use an independent random authorization,
 * not a password. Keep it separate from the opaque wrapped key. */
int ciel_tpm_seal(const uint8_t auth[32], const uint8_t key[32], ciel_sealed_key_t *out);
int ciel_tpm_unseal(const uint8_t auth[32], const ciel_sealed_key_t *blob, uint8_t out[32]);
/* Encrypted sessions, nonempty mask of SHA-256 PCRs 0..23 plus authorization.
 * Requires entropy independent of the TPM. No password-session fallback. */
int ciel_tpm_seal_pcr(const uint8_t auth[32], const uint8_t key[32], ciel_sealed_key_t *out,
                      unsigned pcrs);
int ciel_tpm_unseal_pcr(const uint8_t auth[32], const ciel_sealed_key_t *blob, uint8_t out[32],
                        unsigned pcrs);

/* Zero on success, negative Ciel error with output untouched on failure. */
int ciel_random_bytes(void *out, size_t length);
int ciel_random_uniform(uint32_t upper_exclusive, uint32_t *out);
int ciel_sha256(const void *data, size_t length, uint8_t out[32]);
int ciel_sha384(const void *data, size_t length, uint8_t out[48]);
int ciel_sha512(const void *data, size_t length, uint8_t out[64]);
/* SHA3-224/256/384/512: select by output length in bytes. */
int ciel_sha3(const void *data, size_t length, void *out, size_t out_len);
/* 1..64 output bytes. Pass NULL, 0 for unkeyed hashing. */
int ciel_blake2b(const void *data, size_t length, const void *key, size_t key_len,
                 void *out, size_t out_len);
/* Argon2id v1.3. Separate, 8-byte aligned scratch space; never silently
 * reduce the requested cost. Bound parameters before accepting stored values. */
int ciel_argon2id(const void *password, size_t length, const void *salt, size_t salt_len,
                  unsigned kib, unsigned passes, unsigned lanes, void *work, size_t work_len,
                  uint8_t out[32]);
/* Independent 32-byte Ed25519 seeds and X25519 private keys. */
int ciel_ed25519_public(const uint8_t seed[32], uint8_t public_key[32]);
int ciel_ed25519_sign(const uint8_t seed[32], const void *message, size_t length,
                      uint8_t signature[64]);
int ciel_ed25519_verify(const uint8_t public_key[32], const void *message, size_t length,
                        const uint8_t signature[64]);
int ciel_x25519_public(const uint8_t private_key[32], uint8_t public_key[32]);
/* Raw shared secret, not an application key. Feed it to HKDF with context. */
int ciel_x25519(const uint8_t private_key[32], const uint8_t peer[32], uint8_t secret[32]);
/* Copyable SHA-2 state. Finish consumes the context on success. */
typedef struct { uint64_t opaque[26]; unsigned bits; } ciel_hash_t;
int ciel_hash_init(ciel_hash_t *ctx, unsigned bits);
int ciel_hash_update(ciel_hash_t *ctx, const void *data, size_t length);
int ciel_hash_finish(ciel_hash_t *ctx, void *out, size_t capacity);
int ciel_hmac_sha256(const void *key, size_t key_length, const void *data,
                     size_t length, uint8_t out[32]);
int ciel_hkdf_sha256(const void *key, size_t key_len, const void *salt, size_t salt_len,
                     const void *info, size_t info_len, void *out, size_t length);
int ciel_pbkdf2_sha256(const void *password, size_t password_len, const void *salt,
                       size_t salt_len, uint32_t iterations, void *out, size_t length);

/* In place, separate buffers for key, nonce, AAD and tag. Never repeat a
 * nonce under one key. An authentication failure clears the data buffer. */
/* AES-128 takes 16 key bytes; the others take 32. */
enum { CIEL_AES_256_GCM = 1, CIEL_CHACHA20_POLY1305 = 2, CIEL_AES_128_GCM = 3 };
int ciel_aead_seal(unsigned algorithm, const uint8_t *key, const uint8_t nonce[12],
                   const void *aad, size_t aad_len, void *data, size_t length, uint8_t tag[16]);
int ciel_aead_open(unsigned algorithm, const uint8_t *key, const uint8_t nonce[12],
                   const void *aad, size_t aad_len, void *data, size_t length, const uint8_t tag[16]);

/* Compare fixed-length values without exiting on the first mismatch. */
int ciel_crypto_equal(const void *a, const void *b, size_t length);
void ciel_secret_clear(void *data, size_t length);
