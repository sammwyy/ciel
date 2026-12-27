#include <bearssl.h>
#include <ciel/crypto.h>
#include <ciel/errors.h>

static int crypt(unsigned algorithm, const uint8_t *key, const uint8_t *nonce,
                 const void *aad, size_t aad_len, void *data, size_t length,
                 uint8_t *tag, int encrypt)
{
    if (!key || !nonce || !tag || (!aad && aad_len) || (!data && length))
        return CIEL_ERR_INVALID;
    uint8_t dummy = 0;
    if (!data)
        data = &dummy;
    if (!aad)
        aad = &dummy;
    if (algorithm == CIEL_CHACHA20_POLY1305) {
        br_poly1305_ctmul_run(key, nonce, data, length, aad, aad_len, tag,
                              br_chacha20_ct_run, encrypt);
    } else if (algorithm == CIEL_AES_256_GCM || algorithm == CIEL_AES_128_GCM) {
        const br_block_ctr_class *ctr = br_aes_x86ni_ctr_get_vtable();
        br_ghash ghash = br_ghash_pclmul_get();
        br_aes_gen_ctr_keys keys;
        br_gcm_context gcm;
        if (!ctr)
            ctr = &br_aes_ct_ctr_vtable;
        ctr->init(&keys.vtable, key, algorithm == CIEL_AES_128_GCM ? 16 : 32);
        br_gcm_init(&gcm, &keys.vtable, ghash ? ghash : br_ghash_ctmul);
        br_gcm_reset(&gcm, nonce, 12);
        br_gcm_aad_inject(&gcm, aad, aad_len);
        br_gcm_flip(&gcm);
        br_gcm_run(&gcm, encrypt, data, length);
        br_gcm_get_tag(&gcm, tag);
        ciel_secret_clear(&gcm, sizeof(gcm));
        ciel_secret_clear(&keys, sizeof(keys));
    } else
        return CIEL_ERR_INVALID;
    return 0;
}

int ciel_aead_seal(unsigned algorithm, const uint8_t *key, const uint8_t nonce[12],
                   const void *aad, size_t aad_len, void *data, size_t length, uint8_t tag[16])
{
    return crypt(algorithm, key, nonce, aad, aad_len, data, length, tag, 1);
}

int ciel_aead_open(unsigned algorithm, const uint8_t *key, const uint8_t nonce[12],
                   const void *aad, size_t aad_len, void *data, size_t length, const uint8_t tag[16])
{
    if (!tag)
        return CIEL_ERR_INVALID;
    uint8_t actual[16];
    int status = crypt(algorithm, key, nonce, aad, aad_len, data, length, actual, 0);
    if (!status && !ciel_crypto_equal(actual, tag, sizeof(actual))) {
        ciel_secret_clear(data, length);
        status = CIEL_ERR_ACCESS;
    }
    ciel_secret_clear(actual, sizeof(actual));
    return status;
}
