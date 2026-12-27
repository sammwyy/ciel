#include <ciel/crypto.h>
#include <ciel/errors.h>
#include <ciel/string.h>
#include <libsodium/ed25519_checks.h>
#include <monocypher/monocypher-ed25519.h>

int ciel_blake2b(const void *data, size_t length, const void *key, size_t key_len,
                 void *out, size_t out_len)
{
    if ((!data && length) || (!key && key_len) || key_len > 64 || !out || !out_len || out_len > 64)
        return CIEL_ERR_INVALID;
    crypto_blake2b_keyed(out, out_len, key, key_len, data, length);
    return 0;
}

int ciel_argon2id(const void *password, size_t length, const void *salt, size_t salt_len,
                  unsigned kib, unsigned passes, unsigned lanes, void *work, size_t work_len,
                  uint8_t out[32])
{
    if ((!password && length) || !salt || salt_len < 8 || !out || !work ||
        ((uintptr_t)work & 7) || !passes || !lanes || lanes > 0xffffff || kib / 8 < lanes)
        return CIEL_ERR_INVALID;
    if (kib > work_len / 1024)
        return CIEL_ERR_NO_MEMORY;
    crypto_argon2_config config = {CRYPTO_ARGON2_ID, kib, passes, lanes};
    crypto_argon2_inputs inputs = {password, salt, length, salt_len};
    crypto_argon2(out, 32, work, config, inputs, crypto_argon2_no_extras);
    return 0;
}

static void key_pair(const uint8_t seed[32], uint8_t expanded[64], uint8_t public_key[32])
{
    /* Monocypher consumes and wipes its seed argument. */
    uint8_t copy[32];
    memcpy(copy, seed, sizeof(copy));
    crypto_ed25519_key_pair(expanded, public_key, copy);
}

int ciel_ed25519_public(const uint8_t seed[32], uint8_t public_key[32])
{
    if (!seed || !public_key)
        return CIEL_ERR_INVALID;
    uint8_t expanded[64];
    key_pair(seed, expanded, public_key);
    ciel_secret_clear(expanded, sizeof(expanded));
    return 0;
}

int ciel_ed25519_sign(const uint8_t seed[32], const void *message, size_t length,
                      uint8_t signature[64])
{
    if (!seed || (!message && length) || !signature)
        return CIEL_ERR_INVALID;
    uint8_t expanded[64], public_key[32];
    key_pair(seed, expanded, public_key);
    crypto_ed25519_sign(signature, expanded, message, length);
    ciel_secret_clear(expanded, sizeof(expanded));
    return 0;
}

int ciel_ed25519_verify(const uint8_t public_key[32], const void *message, size_t length,
                        const uint8_t signature[64])
{
    if (!public_key || (!message && length) || !signature)
        return CIEL_ERR_INVALID;
    if (!ge25519_is_canonical(public_key) || ge25519_has_small_order(public_key) ||
        !ge25519_is_canonical(signature) || ge25519_has_small_order(signature) ||
        crypto_ed25519_check(signature, public_key, message, length))
        return CIEL_ERR_ACCESS;
    return 0;
}

int ciel_x25519_public(const uint8_t private_key[32], uint8_t public_key[32])
{
    if (!private_key || !public_key)
        return CIEL_ERR_INVALID;
    crypto_x25519_public_key(public_key, private_key);
    return 0;
}

int ciel_x25519(const uint8_t private_key[32], const uint8_t peer[32], uint8_t secret[32])
{
    if (!private_key || !peer || !secret)
        return CIEL_ERR_INVALID;
    uint8_t shared[32];
    crypto_x25519(shared, private_key, peer);
    int invalid = ciel_crypto_equal(shared, (uint8_t[32]){0}, 32);
    if (!invalid)
        memcpy(secret, shared, sizeof(shared));
    ciel_secret_clear(shared, sizeof(shared));
    return invalid ? CIEL_ERR_ACCESS : 0;
}
