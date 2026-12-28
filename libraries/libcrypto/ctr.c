#include <ciel/crypto.h>
#include <crypto.h>
#include <string.h>

void aes256_ctr_init(aes256_ctr_t *s, const uint8_t key[32], const uint8_t first[16], int little)
{
    const br_block_ctr_class *ctr = br_aes_x86ni_ctr_get_vtable();
    if (!ctr)
        ctr = &br_aes_ct_ctr_vtable;
    ctr->init(&s->keys.vtable, key, 32);
    memcpy(s->counter, first, 16);
    s->little = !!little;
    s->used = 16;
}

void aes256_ctr_update(aes256_ctr_t *s, void *data, size_t length)
{
    uint8_t *p = data;
    while (length--) {
        if (s->used == 16) {
            /* BearSSL takes a 12-byte IV and a big-endian low word.
             * Run one block at a time to support WinZip's LE increment. */
            uint32_t low = 0;
            for (unsigned i = 12; i < 16; i++)
                low = low << 8 | s->counter[i];
            memset(s->stream, 0, 16);
            s->keys.vtable->run(&s->keys.vtable, s->counter, low, s->stream, 16);
            for (unsigned i = 0; i < 16; i++)
                if (++s->counter[s->little ? i : 15 - i])
                    break;
            s->used = 0;
        }
        *p++ ^= s->stream[s->used++];
    }
}

void hmac_sha1_init(hmac_sha1_t *s, const void *key, size_t length)
{
    br_hmac_key_context k;
    br_hmac_key_init(&k, &br_sha1_vtable, key, length);
    br_hmac_init(s, &k, 0);
    ciel_secret_clear(&k, sizeof(k));
}

void hmac_sha1_update(hmac_sha1_t *s, const void *data, size_t length)
{
    if (length)
        br_hmac_update(s, data, length);
}

void hmac_sha1_finish(hmac_sha1_t *s, uint8_t out[20])
{
    br_hmac_out(s, out);
    ciel_secret_clear(s, sizeof(*s));
}
