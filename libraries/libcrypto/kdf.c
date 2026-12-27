#include <bearssl.h>
#include <ciel/crypto.h>
#include <ciel/errors.h>
#include <ciel/string.h>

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

int ciel_pbkdf2_sha256(const void *password, size_t password_len, const void *salt,
                       size_t salt_len, uint32_t iterations, void *out, size_t length)
{
    if ((!password && password_len) || (!salt && salt_len) || !iterations || !out || !length)
        return CIEL_ERR_INVALID;
    br_hmac_key_context key;
    br_hmac_context mac;
    br_hmac_key_init(&key, &br_sha256_vtable, password ? password : "", password_len);
    uint8_t u[32], block[32], *dst = out;
    for (uint32_t index = 1; length; index++) {
        uint8_t counter[4] = {index >> 24, index >> 16, index >> 8, index};
        br_hmac_init(&mac, &key, 0);
        if (salt_len)
            br_hmac_update(&mac, salt, salt_len);
        br_hmac_update(&mac, counter, sizeof(counter));
        br_hmac_out(&mac, u);
        memcpy(block, u, sizeof(block));
        for (uint32_t i = 1; i < iterations; i++) {
            br_hmac_init(&mac, &key, 0);
            br_hmac_update(&mac, u, sizeof(u));
            br_hmac_out(&mac, u);
            for (unsigned j = 0; j < sizeof(block); j++)
                block[j] ^= u[j];
        }
        size_t n = length < sizeof(block) ? length : sizeof(block);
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
