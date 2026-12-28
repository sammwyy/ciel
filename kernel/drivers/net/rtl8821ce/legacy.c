/* Explicit legacy station modes only. WEP and WPA/TKIP are not secure.
 * IEEE 802.11i TKIP key mixing and Michael, three-address data frames. */
#include <ciel/core/digest.h>
#include <ciel/lib/string.h>
#include "security.h"

/* Internal primitive of the bundled BearSSL portable AES implementation. */
void br_aes_ct_bitslice_Sbox(uint32_t *q);

static void stream(const uint8_t *key, unsigned len, uint8_t *p, unsigned n, unsigned skip)
{
    uint8_t s[256], j = 0;
    for (unsigned i = 0; i < 256; i++)
        s[i] = i;
    for (unsigned i = 0; i < 256; i++) {
        j += s[i] + key[i % len];
        uint8_t tmp = s[i];
        s[i] = s[j];
        s[j] = tmp;
    }
    j = 0;
    for (unsigned step = 0; step < n + skip; step++) {
        uint8_t i = step + 1;
        j += s[i];
        uint8_t tmp = s[i];
        s[i] = s[j];
        s[j] = tmp;
        if (step >= skip)
            *p++ ^= s[(uint8_t)(s[i]+s[j])];
    }
    secret_clear(s, sizeof(s));
}

void wpa_group_key(wifi_keys_t *k, const uint8_t *iv, uint8_t *data, unsigned id,
                   const uint8_t *rsc)
{
    uint8_t seed[32];
    memcpy(seed, iv, 16);
    memcpy(seed+16, k->ptk+16, 16);
    stream(seed, 32, data, 32, 256);
    secret_clear(seed, sizeof(seed));
    if (!k->installed || memcmp(data, k->gtk, 32)) {
        uint64_t pn = 0;
        for (int i = 5; i >= 0; i--)
            pn = (pn << 8) | rsc[i];
        for (unsigned i = 0; i < 17; i++)
            k->group[i] = pn;
        memcpy(k->gtk, data, 32);
    }
    k->gtk_id = id;
    k->installed = true;
}

static uint32_t icv(const uint8_t *p, unsigned n)
{
    uint32_t c = UINT32_MAX;
    while (n--) {
        c ^= *p++;
        for (unsigned i = 0; i < 8; i++)
            c = (c >> 1) ^ ((0u - (c & 1)) & 0xedb88320);
    }
    return ~c;
}

static uint16_t word(const uint8_t *p) { return p[0] | (p[1] << 8); }

static uint16_t substitute(uint16_t v)
{
    uint32_t q[8];
    for (unsigned i = 0; i < 8; i++)
        q[i] = (v >> i) & 0x101;
    br_aes_ct_bitslice_Sbox(q);
    unsigned x = 0;
    for (unsigned i = 0; i < 8; i++)
        x |= (q[i] & 0x101) << i;
    unsigned twice = ((x << 1) & 0xfefe) ^ (((x & 0x8080) >> 7) * 0x1b);
    return twice ^ __builtin_bswap16(twice) ^ x;
}

static void packet_key(const uint8_t *tk, const uint8_t *ta, const uint8_t *iv,
                       uint8_t seed[16])
{
    uint16_t p[6] = {word(iv+4), word(iv+6), word(ta), word(ta+2), word(ta+4)};
    for (unsigned round = 0; round < 8; round++) {
        for (unsigned i = 0; i < 5; i++) {
            unsigned off = (i % 4)*4 + (round & 1)*2;
            p[i] += substitute(p[(i+4)%5] ^ word(tk+off));
        }
        p[4] += round;
    }
    p[5] = p[4] + (iv[0] << 8) + iv[2];
    for (unsigned i = 0; i < 6; i++)
        p[i] += substitute(p[(i+5)%6] ^ word(tk+2*i));
    for (unsigned i = 0; i < 6; i++) {
        uint16_t v = p[(i+5)%6] ^ (i < 2 ? word(tk+12+2*i) : 0);
        p[i] += (v >> 1) | (v << 15);
        seed[4+2*i] = p[i];
        seed[5+2*i] = p[i] >> 8;
    }
    memcpy(seed, iv, 3);
    seed[3] = (p[5] ^ word(tk)) >> 1;
    secret_clear(p, sizeof(p));
}

static uint32_t little(const uint8_t *p)
{
    return word(p) | ((uint32_t)word(p+2) << 16);
}

static void michael(const uint8_t *key, const uint8_t *f, unsigned h,
                    const uint8_t *data, unsigned n, uint8_t mic[8])
{
    uint8_t hdr[16] = {0};
    bool to_ap = f[1] & 1;
    memcpy(hdr, f + (to_ap ? 16 : 4), 6);
    memcpy(hdr+6, f + (to_ap ? 10 : 16), 6);
    hdr[12] = h == 26 ? f[24] & 15 : 0;
    uint32_t a = little(key), b = little(key+4);
    for (unsigned i = 0; i < 16 + (n & ~3u) + 8; i += 4) {
        if (i < 16)
            a ^= little(hdr+i);
        else if (i-16+4 <= n)
            a ^= little(data+i-16);
        else if (i-16 <= n) {
            unsigned left = n-(i-16);
            a ^= 0x5au << (8*left);
            for (unsigned j = 0; j < left; j++)
                a ^= (uint32_t)data[i-16+j] << (8*j);
        }
        b ^= (a << 17) | (a >> 15);
        a += b;
        b ^= ((a & 0xff00ff00) >> 8) | ((a & 0x00ff00ff) << 8);
        a += b;
        b ^= (a << 3) | (a >> 29);
        a += b;
        b ^= (a >> 2) | (a << 30);
        a += b;
    }
    for (unsigned i = 0; i < 4; i++) {
        mic[i] = a >> (i*8);
        mic[i+4] = b >> (i*8);
    }
}

static bool protect(wifi_keys_t *k, uint8_t *f, unsigned h, unsigned n, bool tx)
{
    uint8_t seed[16], *iv = f+h, *body = iv + (k->tkip ? 8 : 4);
    unsigned len = n, keylen = 16;
    bool group = !tx && (f[4] & 1);
    const uint8_t *tk = group ? k->gtk : k->ptk+32;
    if (k->tkip) {
        packet_key(tk, f+10, iv, seed);
        if (tx)
            michael(tk+24, f, h, body, n, body+n);
        len += 8;
    } else {
        if (k->wep_bytes != 5 && k->wep_bytes != 13)
            return false;
        memcpy(seed, iv, 3);
        memcpy(seed+3, k->pmk, k->wep_bytes);
        keylen = 3+k->wep_bytes;
    }
    if (tx) {
        uint32_t c = icv(body, len);
        for (unsigned i = 0; i < 4; i++)
            body[len+i] = c >> (8*i);
    }
    stream(seed, keylen, body, len+4, 0);
    secret_clear(seed, sizeof(seed));
    if (tx)
        return true;
    if (icv(body, len) != little(body+len))
        return false;
    if (k->tkip) {
        uint8_t mic[8];
        michael(tk+16, f, h, body, n, mic);
        unsigned diff = 0;
        for (unsigned i = 0; i < 8; i++)
            diff |= mic[i] ^ body[n+i];
        return !diff;
    }
    return true;
}

bool legacy_encrypt(wifi_keys_t *k, uint8_t *f, unsigned n)
{
    if (!k->pairwise || k->tx >= (k->tkip ? 0xffffffffffffULL : 0xffffff))
        return false;
    uint64_t pn = ++k->tx;
    f[1] |= 0x40;
    uint8_t *iv = f+24;
    if (k->tkip) {
        iv[0] = pn >> 8;
        iv[1] = (iv[0] | 32) & 127;
        iv[2] = pn;
        iv[3] = 32;
        for (unsigned i = 0; i < 4; i++)
            iv[4+i] = pn >> (16+8*i);
    } else {
        iv[0] = pn;
        iv[1] = pn >> 8;
        iv[2] = pn >> 16;
        iv[3] = 0;
    }
    return protect(k, f, 24, n, true);
}

bool legacy_decrypt(wifi_keys_t *k, uint8_t *f, unsigned n, unsigned h)
{
    if (!k->pairwise || (h != 24 && h != 26) || n < h+(k->tkip ? 20 : 8))
        return false;
    uint8_t *iv = f+h;
    if (!k->tkip)
        return !iv[3] && protect(k, f, h, n-h-8, false);
    bool group = f[4] & 1;
    if ((group && !k->installed) || iv[3] != (32 | (group ? k->gtk_id << 6 : 0)) ||
        iv[1] != ((iv[0] | 32) & 127))
        return false;
    uint64_t pn = ((uint64_t)little(iv+4) << 16) | (iv[0] << 8) | iv[2];
    uint64_t *last = (group ? k->group : k->unicast) + (h == 26 ? f[24] & 15 : 16);
    if (pn <= *last || !protect(k, f, h, n-h-20, false))
        return false;
    *last = pn;
    return true;
}
