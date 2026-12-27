#include <bearssl.h>
#include <ciel/crypto.h>
#include <ciel/errors.h>
#include <ciel/string.h>

static const br_hash_class *digest(unsigned bits)
{
    switch (bits) {
    case 256: return &br_sha256_vtable;
    case 384: return &br_sha384_vtable;
    case 512: return &br_sha512_vtable;
    default: return NULL;
    }
}

_Static_assert(sizeof(br_hash_compat_context) <= sizeof(((ciel_hash_t *)0)->opaque),
               "SHA-2 state must fit in the public ABI");

int ciel_hash_init(ciel_hash_t *ctx, unsigned bits)
{
    const br_hash_class *hash = digest(bits);
    if (!ctx || !hash)
        return CIEL_ERR_INVALID;
    br_hash_compat_context state = {0};
    hash->init(&state.vtable);
    memcpy(ctx->opaque, &state, sizeof(state));
    ctx->bits = bits;
    return 0;
}

int ciel_hash_update(ciel_hash_t *ctx, const void *data, size_t length)
{
    const br_hash_class *hash = ctx ? digest(ctx->bits) : NULL;
    if (!hash || (!data && length))
        return CIEL_ERR_INVALID;
    if (length) {
        br_hash_compat_context state;
        memcpy(&state, ctx->opaque, sizeof(state));
        hash->update(&state.vtable, data, length);
        memcpy(ctx->opaque, &state, sizeof(state));
        ciel_secret_clear(&state, sizeof(state));
    }
    return 0;
}

int ciel_hash_finish(ciel_hash_t *ctx, void *out, size_t capacity)
{
    const br_hash_class *hash = ctx ? digest(ctx->bits) : NULL;
    if (!hash || !out || capacity < ctx->bits / 8)
        return CIEL_ERR_INVALID;
    br_hash_compat_context state;
    memcpy(&state, ctx->opaque, sizeof(state));
    hash->out(&state.vtable, out);
    ciel_secret_clear(&state, sizeof(state));
    ciel_secret_clear(ctx, sizeof(*ctx));
    return 0;
}

static int hash_once(unsigned bits, const void *data, size_t length, void *out)
{
    if ((!data && length) || !out)
        return CIEL_ERR_INVALID;
    ciel_hash_t ctx;
    ciel_hash_init(&ctx, bits);
    ciel_hash_update(&ctx, data, length);
    return ciel_hash_finish(&ctx, out, bits / 8);
}

int ciel_sha384(const void *data, size_t length, uint8_t out[48])
{
    return hash_once(384, data, length, out);
}

int ciel_sha512(const void *data, size_t length, uint8_t out[64])
{
    return hash_once(512, data, length, out);
}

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
