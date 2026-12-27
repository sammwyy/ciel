#include <bearssl.h>
#include <ciel/crypto.h>
#include <ciel/errors.h>

int ciel_sha256(const void *data, size_t length, uint8_t out[32])
{
    if ((!data && length) || !out)
        return CIEL_ERR_INVALID;
    br_sha256_context ctx;
    br_sha256_init(&ctx);
    if (length)
        br_sha256_update(&ctx, data, length);
    br_sha256_out(&ctx, out);
    ciel_secret_clear(&ctx, sizeof(ctx));
    return 0;
}

int ciel_hmac_sha256(const void *key, size_t key_length, const void *data,
                     size_t length, uint8_t out[32])
{
    if (!key || !key_length || (!data && length) || !out)
        return CIEL_ERR_INVALID;
    br_hmac_key_context kc;
    br_hmac_context ctx;
    br_hmac_key_init(&kc, &br_sha256_vtable, key, key_length);
    br_hmac_init(&ctx, &kc, 0);
    if (length)
        br_hmac_update(&ctx, data, length);
    br_hmac_out(&ctx, out);
    ciel_secret_clear(&ctx, sizeof(ctx));
    ciel_secret_clear(&kc, sizeof(kc));
    return 0;
}
