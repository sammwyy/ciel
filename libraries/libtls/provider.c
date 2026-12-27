/* Private Mbed TLS port. Keep protocol state in libtls and use the same
 * authenticated record and SHA-2 implementations as SDK clients. */
#include "common.h"
#include "psa_crypto_aead.h"
#include <mbedtls/sha256.h>
#include <mbedtls/sha512.h>
#include <ciel/crypto.h>
#include <ciel/string.h>

void mbedtls_sha256_init(ciel_hash_t *ctx) { memset(ctx, 0, sizeof(*ctx)); }
void mbedtls_sha512_init(ciel_hash_t *ctx) { mbedtls_sha256_init(ctx); }
void mbedtls_sha256_free(ciel_hash_t *ctx) { if (ctx) ciel_secret_clear(ctx, sizeof(*ctx)); }
void mbedtls_sha512_free(ciel_hash_t *ctx) { mbedtls_sha256_free(ctx); }
void mbedtls_sha256_clone(ciel_hash_t *dst, const ciel_hash_t *src) { *dst = *src; }
void mbedtls_sha512_clone(ciel_hash_t *dst, const ciel_hash_t *src) { *dst = *src; }

int mbedtls_sha256_starts(ciel_hash_t *ctx, int is224)
{
    return is224 ? MBEDTLS_ERR_SHA256_BAD_INPUT_DATA : ciel_hash_init(ctx, 256);
}

int mbedtls_sha512_starts(ciel_hash_t *ctx, int is384)
{
    return ciel_hash_init(ctx, is384 ? 384 : 512);
}

int mbedtls_sha256_update(ciel_hash_t *ctx, const unsigned char *input, size_t n)
{
    return ciel_hash_update(ctx, input, n);
}

int mbedtls_sha512_update(ciel_hash_t *ctx, const unsigned char *input, size_t n)
{
    return ciel_hash_update(ctx, input, n);
}

int mbedtls_sha256_finish(ciel_hash_t *ctx, unsigned char *out)
{
    return ciel_hash_finish(ctx, out, 32);
}

int mbedtls_sha512_finish(ciel_hash_t *ctx, unsigned char *out)
{
    return ciel_hash_finish(ctx, out, ctx->bits == 384 ? 48 : 64);
}

static unsigned algorithm(const psa_key_attributes_t *attr, size_t size, psa_algorithm_t alg)
{
    size_t bits = psa_get_key_bits(attr);
    if (bits / 8 > size)
        return 0;
    if (alg == PSA_ALG_GCM && psa_get_key_type(attr) == PSA_KEY_TYPE_AES)
        return bits == 128 ? CIEL_AES_128_GCM : bits == 256 ? CIEL_AES_256_GCM : 0;
    if (alg == PSA_ALG_CHACHA20_POLY1305 && psa_get_key_type(attr) == PSA_KEY_TYPE_CHACHA20 &&
        bits == 256)
        return CIEL_CHACHA20_POLY1305;
    return 0;
}

psa_status_t mbedtls_psa_aead_encrypt(const psa_key_attributes_t *attr,
    const uint8_t *key, size_t size, psa_algorithm_t alg, const uint8_t *nonce, size_t iv_len,
    const uint8_t *aad, size_t aad_len, const uint8_t *plain, size_t n,
    uint8_t *cipher, size_t cap, size_t *written)
{
    *written = 0;
    unsigned id = algorithm(attr, size, alg);
    if (!id || iv_len != 12)
        return PSA_ERROR_NOT_SUPPORTED;
    if (cap < 16 || cap - 16 < n)
        return PSA_ERROR_BUFFER_TOO_SMALL;
    if (n && plain != cipher)
        memmove(cipher, plain, n);
    if (ciel_aead_seal(id, key, nonce, aad, aad_len, cipher, n, cipher + n))
        return PSA_ERROR_INVALID_ARGUMENT;
    *written = n + 16;
    return PSA_SUCCESS;
}

psa_status_t mbedtls_psa_aead_decrypt(const psa_key_attributes_t *attr,
    const uint8_t *key, size_t size, psa_algorithm_t alg, const uint8_t *nonce, size_t iv_len,
    const uint8_t *aad, size_t aad_len, const uint8_t *cipher, size_t n,
    uint8_t *plain, size_t cap, size_t *written)
{
    *written = 0;
    unsigned id = algorithm(attr, size, alg);
    if (!id || iv_len != 12)
        return PSA_ERROR_NOT_SUPPORTED;
    if (n < 16)
        return PSA_ERROR_INVALID_SIGNATURE;
    n -= 16;
    if (n > cap)
        return PSA_ERROR_BUFFER_TOO_SMALL;
    uint8_t tag[16];
    memcpy(tag, cipher + n, sizeof(tag));
    if (n && plain != cipher)
        memmove(plain, cipher, n);
    if (ciel_aead_open(id, key, nonce, aad, aad_len, plain, n, tag))
        return PSA_ERROR_INVALID_SIGNATURE;
    *written = n;
    return PSA_SUCCESS;
}
