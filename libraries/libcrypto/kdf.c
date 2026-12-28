#include <bearssl.h>
#include <ciel/crypto.h>
#include <ciel/errors.h>
#include <ciel/string.h>
#include <crypto.h>

int ciel_hkdf_sha256(const void *key, size_t key_len, const void *salt, size_t salt_len,
                     const void *info, size_t info_len, void *out, size_t length)
{
    if ((!key && key_len) || (!salt && salt_len) || (!info && info_len) ||
        !out || !length || length > 255 * 32)
        return CIEL_ERR_INVALID;
    br_hkdf_context ctx;
    br_hkdf_init(&ctx, &br_sha256_vtable, salt ? salt : BR_HKDF_NO_SALT, salt_len);
    if (key_len)
        br_hkdf_inject(&ctx, key, key_len);
    br_hkdf_flip(&ctx);
    size_t n = br_hkdf_produce(&ctx, info ? info : "", info_len, out, length);
    ciel_secret_clear(&ctx, sizeof(ctx));
    return n == length ? 0 : CIEL_ERR_IO;
}

static int pbkdf2(const br_hash_class *hash, const void *password, size_t password_len,
                  const void *salt, size_t salt_len, uint32_t iterations, void *out, size_t length)
{
    unsigned bytes = (hash->desc >> BR_HASHDESC_OUT_OFF) & BR_HASHDESC_OUT_MASK;
    if ((!password && password_len) || (!salt && salt_len) || !iterations || !out || !length ||
        length > (uint64_t)UINT32_MAX * bytes)
        return CIEL_ERR_INVALID;
    br_hmac_key_context key;
    br_hmac_context mac;
    br_hmac_key_init(&key, hash, password ? password : "", password_len);
    uint8_t u[32], block[32], *dst = out;
    for (uint32_t index = 1; length; index++) {
        uint8_t counter[4] = {index >> 24, index >> 16, index >> 8, index};
        br_hmac_init(&mac, &key, 0);
        if (salt_len)
            br_hmac_update(&mac, salt, salt_len);
        br_hmac_update(&mac, counter, sizeof(counter));
        br_hmac_out(&mac, u);
        memcpy(block, u, bytes);
        for (uint32_t i = 1; i < iterations; i++) {
            br_hmac_init(&mac, &key, 0);
            br_hmac_update(&mac, u, bytes);
            br_hmac_out(&mac, u);
            for (unsigned j = 0; j < bytes; j++)
                block[j] ^= u[j];
        }
        size_t n = length < bytes ? length : bytes;
        memcpy(dst, block, n);
        dst += n;
        length -= n;
    }
    ciel_secret_clear(&mac, sizeof(mac));
    ciel_secret_clear(&key, sizeof(key));
    ciel_secret_clear(u, sizeof(u));
    ciel_secret_clear(block, sizeof(block));
    return 0;
}

int ciel_pbkdf2_sha256(const void *password, size_t password_len, const void *salt,
                       size_t salt_len, uint32_t iterations, void *out, size_t length)
{
    return pbkdf2(&br_sha256_vtable, password, password_len, salt, salt_len, iterations, out, length);
}

int pbkdf2_sha1(const void *password, size_t password_len, const void *salt,
                size_t salt_len, uint32_t iterations, void *out, size_t length)
{
    return pbkdf2(&br_sha1_vtable, password, password_len, salt, salt_len, iterations, out, length);
}
