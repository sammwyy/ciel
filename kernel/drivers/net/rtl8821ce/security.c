/* WPA2-Personal/CCMP and explicit WPA-Personal/TKIP. The PMK is derived in ring 3. */
#include <ciel/core/digest.h>
#include <ciel/lib/string.h>
#include <bearssl.h>
#include "security.h"

const uint8_t station_rsn[22] = {
    48,20, 1,0, 0,15,172,4, 1,0, 0,15,172,4, 1,0, 0,15,172,2, 0,0
};
const uint8_t station_wpa[24] = {
    221,22, 0,80,242,1, 1,0, 0,80,242,2, 1,0, 0,80,242,2, 1,0, 0,80,242,2
};

static unsigned be16(const uint8_t *p) { return (p[0] << 8) | p[1]; }
static bool equal(const uint8_t *a, const uint8_t *b, unsigned n)
{
    unsigned diff = 0;
    while (n--)
        diff |= *a++ ^ *b++;
    return !diff;
}

bool rsn_supported(const uint8_t *ie, unsigned n)
{
    if (n < 20 || ie[1] + 2u != n || memcmp(ie + 2, station_rsn + 2, 6))
        return false;
    unsigned i = 8;
    for (unsigned suite = 0; suite < 2; suite++) {
        if (i + 2 > n)
            return false;
        unsigned count = ie[i] | ie[i + 1] << 8;
        i += 2;
        if (count > (n - i) / 4)
            return false;
        bool found = false;
        for (unsigned j = 0; j < count; j++, i += 4)
            found |= !memcmp(ie + i, station_rsn + (suite ? 16 : 10), 4);
        if (!found)
            return false;
    }
    return i == n || (i + 2 <= n && !(ie[i] & 0x40)); /* no mandatory PMF */
}

static void hmac(const br_hash_class *hash, const uint8_t *key, unsigned size, const void *data, unsigned n,
                 uint8_t *out, unsigned length)
{
    br_hmac_key_context k;
    br_hmac_context mac;
    br_hmac_key_init(&k, hash, key, size);
    br_hmac_init(&mac, &k, length);
    br_hmac_update(&mac, data, n);
    br_hmac_out(&mac, out);
    secret_clear(&mac, sizeof(mac));
    secret_clear(&k, sizeof(k));
}

static void sorted(uint8_t *out, const uint8_t *a, const uint8_t *b, unsigned n)
{
    bool first = memcmp(a, b, n) < 0;
    memcpy(out, first ? a : b, n);
    memcpy(out + n, first ? b : a, n);
}

static void derive(wifi_keys_t *k, const uint8_t *mac, const uint8_t *ap)
{
    uint8_t input[100] = "Pairwise key expansion";
    sorted(input + 23, mac, ap, 6);
    sorted(input + 35, k->snonce, k->anonce, 32);
    for (unsigned i = 0; i < 4; i++) {
        input[99] = i;
        hmac(&br_sha1_vtable, k->pmk, 32, input, sizeof(input), k->ptk + i * 20, i == 3 ? 4 : 20);
    }
    secret_clear(input, sizeof(input));
}

/* RFC 3394, in place. The caller has already checked the EAPOL MIC. */
static bool unwrap(const uint8_t *key, uint8_t *p, unsigned n)
{
    if (n < 24 || (n & 7))
        return false;
    br_aes_ct_cbcdec_keys aes;
    br_aes_ct_cbcdec_init(&aes, key, 16);
    uint8_t block[16];
    unsigned words = n / 8 - 1;
    for (unsigned t = words * 6; t; t--) {
        uint8_t iv[16] = {0};
        unsigned i = (t - 1) % words + 1;
        memcpy(block, p, 8);
        block[6] ^= t >> 8;
        block[7] ^= t;
        memcpy(block + 8, p + i * 8, 8);
        br_aes_ct_cbcdec_run(&aes, iv, block, 16);
        memcpy(p, block, 8);
        memcpy(p + i * 8, block + 8, 8);
        secret_clear(iv, sizeof(iv));
    }
    secret_clear(block, sizeof(block));
    secret_clear(&aes, sizeof(aes));
    static const uint8_t check[8] = {166,166,166,166,166,166,166,166};
    return equal(p, check, 8);
}

static bool group_key(wifi_keys_t *k, uint8_t *p, unsigned n, bool pair,
                      const uint8_t *rsc)
{
    if (!unwrap(k->ptk + 16, p, n))
        return false;
    const uint8_t *gtk = NULL;
    bool rsn = false;
    for (unsigned i = 8; i < n;) {
        if (p[i] == 221 && (i + 1 == n || !p[i+1]))
            break;
        if (i + 2 > n || p[i+1] + 2u > n - i)
            return false;
        unsigned length = p[i+1] + 2;
        if (p[i] == 48) {
            if (rsn || length != k->rsn_size || memcmp(p+i, k->rsn, length))
                return false;
            rsn = true;
        } else if (length == 24 && !memcmp(p+i, "\xdd\x16\x00\x0f\xac\x01", 6)) {
            if (gtk)
                return false;
            gtk = p+i+6;
        }
        i += length;
    }
    if (!gtk || (pair && !rsn))
        return false;
    if (!k->installed || !equal(k->gtk, gtk + 2, 16)) {
        uint64_t pn = 0;
        for (int i = 5; i >= 0; i--)
            pn = (pn << 8) | rsc[i];
        for (unsigned i = 0; i < 17; i++)
            k->group[i] = pn;
        memcpy(k->gtk, gtk + 2, 16);
    }
    k->gtk_id = gtk[0] & 3;
    return true;
}

unsigned key_message(wifi_keys_t *k, const uint8_t *mac, const uint8_t *ap,
                     uint8_t *m, unsigned n, uint8_t reply[123])
{
    bool wpa = k->tkip;
    const br_hash_class *hash = wpa ? &br_md5_vtable : &br_sha1_vtable;
    if (n < 99 || n > 1024 || (m[0] != 1 && m[0] != 2) || m[1] != 3 ||
        be16(m+2) != n-4 || m[4] != (wpa ? 254 : 2) || be16(m+97) != n-99)
        return 0;
    unsigned info = be16(m+5);
    bool first = info == (wpa ? 0x89 : 0x8a);
    bool pair = wpa ? (info & ~0x200) == 0x1c9 : info == 0x13ca;
    bool group = wpa ? (info & ~0x70) == 0x381 : info == 0x1382;
    if ((!first && !pair && !group) || (first && k->pairwise) ||
        (!first && !k->started) || (group && !k->pairwise))
        return 0;
    int order = memcmp(m+9, k->replay, 8);
    if (first) {
        if (k->started && (order < 0 || (!order && memcmp(k->anonce, m+17, 32))))
            return 0;
        memcpy(k->anonce, m+17, 32);
        derive(k, mac, ap);
        k->started = true;
    } else {
        if (order < 0 || (!order && (!pair || !k->pairwise)) ||
            (pair && memcmp(m+17, k->anonce, 32)))
            return 0;
        uint8_t mic[16], expected[16];
        memcpy(mic, m+81, 16);
        memset(m+81, 0, 16);
        hmac(hash, k->ptk, 16, m, n, expected, 16);
        if (!equal(mic, expected, 16))
            return 0;
        /* M3 retries may need another M4, never a reinstall or PN reset. */
        if (wpa) {
            if (pair && (n-99 != k->rsn_size || memcmp(m+99, k->rsn, n-99)))
                return 0;
            if (group) {
                if (n != 131 || be16(m+7) != 32)
                    return 0;
                wpa_group_key(k, m+49, m+99, (info >> 4) & 3, m+65);
            }
        } else {
            if (!(pair && k->installed) && !group_key(k, m+99, n-99, pair, m+65))
                return 0;
            k->installed = true;
        }
        k->pairwise = true;
        secret_clear(k->pmk, sizeof(k->pmk));
    }
    memcpy(k->replay, m+9, 8);
    unsigned ie_len = wpa ? sizeof(station_wpa) : sizeof(station_rsn);
    unsigned bytes = 99 + (first ? ie_len : 0);
    memset(reply, 0, bytes);
    reply[0] = wpa ? 1 : 2;
    reply[1] = 3;
    reply[3] = bytes - 4;
    reply[4] = m[4];
    reply[5] = 1 | (m[5] & 2);
    reply[6] = (wpa ? 1 : 2) | (group ? info & 0x30 : 8);
    if (wpa)
        reply[8] = 32;
    memcpy(reply+9, k->replay, 8);
    if (first) {
        memcpy(reply+17, k->snonce, 32);
        reply[98] = ie_len;
        memcpy(reply+99, wpa ? station_wpa : station_rsn, ie_len);
    }
    hmac(hash, k->ptk, 16, reply, bytes, reply+81, 16);
    return bytes;
}

/* 802.11 CCMP with a three-address header. PN is little endian on the
 * wire, big endian in the nonce. Only advance RX counters after the MIC. */
static bool ccmp(const uint8_t *key, uint8_t *f, unsigned h, unsigned len, bool tx)
{
    uint8_t *iv = f+h, *body = iv+8;
    uint8_t tid = h == 26 ? f[24] & 15 : 0;
    uint8_t nonce[13] = {tid};
    memcpy(nonce+1, f+10, 6);
    for (unsigned i = 0; i < 6; i++)
        nonce[12-i] = iv[i < 2 ? i : i+2];
    uint8_t aad[24] = {f[0] & 0x8f, f[1] & 0xc7};
    memcpy(aad+2, f+4, 18);
    aad[20] = f[22] & 15;
    aad[22] = tid;
    br_aes_ct_ctrcbc_keys aes;
    br_ccm_context ctx;
    br_aes_ct_ctrcbc_init(&aes, key, 16);
    br_ccm_init(&ctx, &aes.vtable);
    unsigned alen = h - 2;
    bool ok = br_ccm_reset(&ctx, nonce, 13, alen, len, 8);
    if (ok) {
        br_ccm_aad_inject(&ctx, aad, alen);
        br_ccm_flip(&ctx);
        br_ccm_run(&ctx, tx, body, len);
        if (tx)
            br_ccm_get_tag(&ctx, body+len);
        else
            ok = br_ccm_check_tag(&ctx, body+len);
    }
    secret_clear(&ctx, sizeof(ctx));
    secret_clear(&aes, sizeof(aes));
    return ok;
}

bool ccmp_encrypt(wifi_keys_t *k, uint8_t *frame, unsigned payload)
{
    if (!k->installed || k->tx >= 0xffffffffffffULL)
        return false;
    uint64_t pn = ++k->tx;
    frame[1] |= 0x40;
    frame[26] = 0;
    frame[27] = 0x20;
    for (unsigned i = 0; i < 6; i++, pn >>= 8)
        frame[24 + (i < 2 ? i : i+2)] = pn;
    return ccmp(k->ptk+32, frame, 24, payload, true);
}

bool ccmp_decrypt(wifi_keys_t *k, uint8_t *f, unsigned n, unsigned h)
{
    if (!k->installed || (h != 24 && h != 26) || n < h+16)
        return false;
    bool group = f[4] & 1;
    const uint8_t *iv = f+h;
    if (iv[2] || iv[3] != (0x20 | (group ? k->gtk_id << 6 : 0)))
        return false;
    uint64_t pn = 0;
    for (int i = 5; i >= 0; i--)
        pn = (pn << 8) | iv[i < 2 ? i : i+2];
    unsigned tid = h == 26 ? f[24] & 15 : 16;
    uint64_t *last = (group ? k->group : k->unicast) + tid;
    if (pn <= *last || !ccmp(group ? k->gtk : k->ptk+32, f, h, n-h-16, false))
        return false;
    *last = pn;
    return true;
}
