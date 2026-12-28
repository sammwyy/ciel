#pragma once
#include <bearssl_block.h>
#include <bearssl_hmac.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    br_aes_gen_ctr_keys keys;
    uint8_t counter[16], stream[16];
    unsigned used, little;
} aes256_ctr_t;

/* Pass the first counter block in wire order. Never reuse counters under
 * a key. CTR does not authenticate; clear the context when done. */
void aes256_ctr_init(aes256_ctr_t *s, const uint8_t key[32], const uint8_t first[16], int little);
void aes256_ctr_update(aes256_ctr_t *s, void *data, size_t length);

/* SHA-1 for legacy format interoperability only. Finish consumes the state. */
typedef br_hmac_context hmac_sha1_t;
void hmac_sha1_init(hmac_sha1_t *s, const void *key, size_t length);
void hmac_sha1_update(hmac_sha1_t *s, const void *data, size_t length);
void hmac_sha1_finish(hmac_sha1_t *s, uint8_t out[20]);
int pbkdf2_sha1(const void *password, size_t password_len, const void *salt,
                size_t salt_len, uint32_t iterations, void *out, size_t length);
#ifdef __cplusplus
}
#endif
