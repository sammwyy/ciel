/* TPM 2.0 Part 1: salted, unbound SHA-256 sessions. Only Create and
 * Unseal carry secrets. Each gets a fresh single-use authorization. */
#include <ciel/core/digest.h>
#include <ciel/device/entropy.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/errors.h>
#include <bearssl.h>
#include "tpm_internal.h"

static void mac(const uint8_t *key, unsigned n, const void *data, unsigned size, uint8_t out[32])
{
    br_hmac_key_context k;
    br_hmac_context h;
    br_hmac_key_init(&k, &br_sha256_vtable, key, n);
    br_hmac_init(&h, &k, 32);
    br_hmac_update(&h, data, size);
    br_hmac_out(&h, out);
    secret_clear(&k, sizeof(k));
    secret_clear(&h, sizeof(h));
}

/* KDFa with two SHA-256 nonces and a three-letter, NUL-terminated label. */
static void derive(const uint8_t *key, unsigned size, const char label[4],
                   const uint8_t newer[32], const uint8_t older[32],
                   unsigned counter, unsigned bits, uint8_t out[32])
{
    uint8_t input[76];
    put32(input, counter);
    memcpy(input+4, label, 4);
    memcpy(input+8, newer, 32);
    memcpy(input+40, older, 32);
    put32(input+72, bits);
    mac(key, size, input, sizeof(input), out);
}

static int salt_ecc(const uint8_t point[65], uint8_t encrypted[68], uint8_t salt[32])
{
    const br_ec_impl *ec = &br_ec_p256_m31;
    size_t size;
    const uint8_t *order = ec->order(BR_EC_secp256r1, &size);
    uint8_t scalar[32], ephemeral[65], shared[65], input[107];
    int status = independent_entropy(scalar);
    if (status)
        goto done;
    status = CIEL_ERR_IO;
    if (size != 32 || !memcmp(scalar, (uint8_t[32]){0}, 32) || memcmp(scalar, order, 32) >= 0)
        goto done;
    memcpy(shared, point, 65);
    if (ec->mulgen(ephemeral, scalar, 32, BR_EC_secp256r1) != 65 ||
        !ec->mul(shared, 65, scalar, 32, BR_EC_secp256r1))
        goto done;
    put16(encrypted, 32);
    memcpy(encrypted+2, ephemeral+1, 32);
    put16(encrypted+34, 32);
    memcpy(encrypted+36, ephemeral+33, 32);
    /* KDFe(Ze, "SECRET", ephemeral.x, parent.x, 256). */
    put32(input, 1);
    memcpy(input+4, shared+1, 32);
    memcpy(input+36, "SECRET", 7);
    memcpy(input+43, ephemeral+1, 32);
    memcpy(input+75, point+1, 32);
    sha256(input, sizeof(input), salt);
    status = 0;
done:
    secret_clear(scalar, sizeof(scalar));
    secret_clear(shared, sizeof(shared));
    secret_clear(input, sizeof(input));
    return status;
}

int tpm_start(packet_t *p, unsigned parent, const uint8_t point[65], bool policy, tpm_session_t *s)
{
    uint8_t salt[32], *b = p->bytes;
    int result = kernel_random(s->caller, 32);
    if (result != 32)
        return result < 0 ? result : CIEL_ERR_IO;
    put32(b+10, parent);
    put32(b+14, 0x40000007); /* TPM_RH_NULL */
    put16(b+18, 32);
    memcpy(b+20, s->caller, 32);
    put16(b+52, 68);
    result = salt_ecc(point, b+54, salt);
    if (result)
        return result;
    b[122] = policy ? 1 : 0;
    put16(b+123, 10); /* TPM_ALG_XOR, KDFa with SHA-256 */
    put16(b+125, 11);
    put16(b+127, 11);
    int n = tpm_submit(p, 129, START_AUTH);
    result = n < 0 ? n : CIEL_ERR_IO;
    if (n >= 14 && b[10] == (policy ? 3 : 2)) {
        s->handle = value(b+10);
        if (n == 48 && word(b+14) == 32) {
            memcpy(s->tpm, b+16, 32);
            derive(salt, 32, "ATH", s->tpm, s->caller, 1, 256, s->key);
            result = 0;
        }
    }
    secret_clear(salt, sizeof(salt));
    return result;
}

int tpm_policy(packet_t *p, unsigned session, unsigned mask, uint8_t digest[32])
{
    uint8_t *b = p->bytes;
    put32(b+10, session);
    put16(b+14, 0); /* Have the TPM use its current PCR values. */
    put32(b+16, 1);
    put16(b+20, 11);
    b[22] = 3;
    b[23] = mask;
    b[24] = mask >> 8;
    b[25] = mask >> 16;
    if (tpm_submit(p, 26, POLICY_PCR) != 10)
        return CIEL_ERR_IO;
    put32(b+10, session);
    if (tpm_submit(p, 14, POLICY_AUTH_VALUE) != 10)
        return CIEL_ERR_IO;
    put32(b+10, session);
    if (tpm_submit(p, 14, POLICY_DIGEST) != 44 || word(b+10) != 32)
        return CIEL_ERR_IO;
    memcpy(digest, b+12, 32);
    return 0;
}

static void parameter(tpm_session_t *s, unsigned size, bool response, uint8_t *data, unsigned n)
{
    uint8_t pad[32];
    for (unsigned i = 0; i < n; i += 32) {
        derive(s->key, size, "XOR", response ? s->tpm : s->caller,
               response ? s->caller : s->tpm, 1 + i/32, n*8, pad);
        for (unsigned j = 0; j < 32 && i+j < n; j++)
            data[i+j] ^= pad[j];
    }
    secret_clear(pad, sizeof(pad));
}

/* cpHash includes the object Name, not the transient handle. rpHash
 * includes the success response code. Both cover the wire ciphertext. */
static void authorize(tpm_session_t *s, unsigned size, unsigned command, const uint8_t *name,
                      const uint8_t *params, unsigned n, uint8_t flags, uint8_t result[32])
{
    br_sha256_context h;
    uint8_t input[97];
    br_sha256_init(&h);
    put32(input, 0);
    put32(input+4, command);
    br_sha256_update(&h, input + (name ? 4 : 0), name ? 4 : 8);
    if (name)
        br_sha256_update(&h, name, 34);
    br_sha256_update(&h, params, n);
    br_sha256_out(&h, input);
    memcpy(input+32, name ? s->caller : s->tpm, 32);
    memcpy(input+64, name ? s->tpm : s->caller, 32);
    input[96] = flags;
    mac(s->key, size, input, sizeof(input), result);
    secret_clear(&h, sizeof(h));
    secret_clear(input, sizeof(input));
}

int tpm_authorized(packet_t *p, tpm_session_t *s, unsigned command, unsigned object,
                   const uint8_t name[34], const uint8_t *auth, unsigned length)
{
    uint8_t *b = p->bytes, *params = b+SESSION_PARAMS;
    unsigned size = auth ? 64 : 32;
    bool create = command == CREATE;
    if (length > sizeof(*p) - SESSION_PARAMS ||
        (create ? length < 70 || word(params) != 68 : command != UNSEAL || length))
        return CIEL_ERR_INVALID;
    int result = kernel_random(s->caller, 32);
    if (result != 32)
        return result < 0 ? result : CIEL_ERR_IO;
    if (auth)
        memcpy(s->key+32, auth, 32);
    put32(b+10, object);
    put32(b+14, SESSION_PARAMS-18);
    put32(b+18, s->handle);
    put16(b+22, 32);
    memcpy(b+24, s->caller, 32);
    b[56] = create ? 0x20 : 0x40; /* decrypt request or encrypt response */
    put16(b+57, 32);
    if (create)
        parameter(s, size, false, params+2, 68);
    authorize(s, size, command, name, params, length, b[56], b+59);
    int n = tpm_submit(p, SESSION_PARAMS + length, command);
    if (n < 0)
        return n;
    if (n < 83 || value(b+10) != (unsigned)n-83)
        return CIEL_ERR_IO;
    uint8_t *reply = b+n-69;
    if (word(reply) != 32 || word(reply+35) != 32)
        return CIEL_ERR_IO;
    memcpy(s->tpm, reply+2, 32);
    uint8_t expected[32];
    authorize(s, size, command, NULL, b+14, n-83, reply[34], expected);
    unsigned different = 0;
    for (unsigned i = 0; i < 32; i++)
        different |= expected[i] ^ reply[37+i];
    if (different || (reply[34] & 1))
        return CIEL_ERR_ACCESS;
    s->handle = 0; /* continueSession was clear. */
    if (!create) {
        if (n-83 != 34 || word(b+14) != 32)
            return CIEL_ERR_IO;
        parameter(s, size, true, b+16, 32);
    }
    return n;
}
