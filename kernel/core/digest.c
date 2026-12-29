/* SHA-256 (FIPS 180-4) for boot artifacts, accounts and device seeds. */
#include <ciel/core/module.h>
#include <ciel/core/accounts.h>
#include <ciel/lib/string.h>

static uint32_t ror(uint32_t x, unsigned n)
{
    return x >> n | x << (32 - n);
}

static void compress(uint32_t state[8], const uint8_t *block)
{
    static const uint32_t k[] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
    };
    uint32_t w[64];
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
    for (unsigned i = 0; i < 64; i++) {
        if (i < 16) {
            __builtin_memcpy(w+i, block + 4*i, 4);
            w[i] = __builtin_bswap32(w[i]);
        } else {
            uint32_t x = w[i-15], y = w[i-2];
            w[i] = w[i-16] + (ror(x,7) ^ ror(x,18) ^ (x >> 3)) + w[i-7] +
                   (ror(y,17) ^ ror(y,19) ^ (y >> 10));
        }
        uint32_t t = h + (ror(e,6) ^ ror(e,11) ^ ror(e,25)) +
                     ((e & f) ^ (~e & g)) + k[i] + w[i];
        uint32_t u = (ror(a,2) ^ ror(a,13) ^ ror(a,22)) +
                     ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t;
        d = c; c = b; b = a; a = t + u;
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
    state[4] += e; state[5] += f; state[6] += g; state[7] += h;
}

static const uint32_t initial[] = {
    0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,
    0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19
};

void sha256(const void *data, size_t length, void *result)
{
    uint32_t h[8];
    memcpy(h, initial, sizeof(h));
    const uint8_t *p = data;
    uint64_t bits = __builtin_bswap64((uint64_t)length * 8);
    while (length >= 64) {
        compress(h, p);
        p += 64;
        length -= 64;
    }
    uint8_t tail[128] = {0};
    memcpy(tail, p, length);
    tail[length] = 0x80;
    memcpy(tail + (length >= 56 ? 120 : 56), &bits, 8);
    compress(h, tail);
    if (length >= 56)
        compress(h, tail + 64);
    for (unsigned i = 0; i < 8; i++)
        h[i] = __builtin_bswap32(h[i]);
    memcpy(result, h, 32);
    secret_clear(h, sizeof(h));
    secret_clear(tail, sizeof(tail));
}

bool module_digest_matches(const void *data, size_t length, const uint8_t expected[32])
{
    uint8_t actual[32];
    sha256(data, length, actual);
    return !memcmp(actual, expected, 32);
}

void secret_clear(void *data, size_t bytes)
{
    volatile uint8_t *p = data;
    while (bytes--)
        *p++ = 0;
}

/* RFC 8018 PBKDF2-HMAC-SHA256, exactly one 32-byte output block.
 * CIEL-DATA-2 fixes the cost: neither unbounded work nor weaker parameters
 * can be requested by editing an individual credential record. */
void account_derive(const char *password, const uint8_t salt[16], uint8_t hash[32])
{
    struct {
        uint8_t key[64], block[64], result[32];
        uint32_t pad[2][8], h[8];
    } s = {0};
    size_t len = strlen(password);
    if (len > 64)
        sha256(password, len, s.key);
    else
        memcpy(s.key, password, len);
    for (unsigned side = 0; side < 2; side++) {
        for (unsigned j = 0; j < 64; j++)
            s.block[j] = s.key[j] ^ (side ? 0x5c : 0x36);
        memcpy(s.pad[side], initial, sizeof(initial));
        compress(s.pad[side], s.block);
    }
    memset(s.block, 0, 64);
    memcpy(s.block, salt, 16);
    s.block[19] = 1;
    s.block[20] = 0x80;
    s.block[62] = 2;
    s.block[63] = 160; /* (64 + 20) * 8 */
    for (unsigned round = 0; round < 600000; round++) {
        for (unsigned side = 0; side < 2; side++) {
            __builtin_memcpy(s.h, s.pad[side], sizeof(s.h));
            compress(s.h, s.block);
            for (unsigned j = 0; j < 8; j++) {
                uint32_t word = __builtin_bswap32(s.h[j]);
                __builtin_memcpy(s.block + j * 4, &word, 4);
            }
            s.block[32] = 0x80;
            s.block[62] = 3;
            s.block[63] = 0; /* (64 + 32) * 8 */
        }
        for (unsigned j = 0; j < 32; j++)
            s.result[j] ^= s.block[j];
    }
    memcpy(hash, s.result, 32);
    secret_clear(&s, sizeof(s));
}

bool account_verify(const char *password, const uint8_t salt[16], const uint8_t expected[32])
{
    uint8_t hash[32];
    account_derive(password, salt, hash);
    volatile unsigned diff = 0;
    for (unsigned j = 0; j < 32; j++)
        diff |= hash[j] ^ expected[j];
    secret_clear(hash, sizeof(hash));
    return diff == 0;
}
