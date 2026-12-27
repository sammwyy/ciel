#include <bearssl.h>
#include <ciel/api.h>
#include <ciel/crypto.h>
#include <ciel/string.h>
#include <sys/random.h>

static int vectors(void)
{
    static const uint8_t abc[32] = {
        0xba,0x78,0x16,0xbf,0x8f,0x01,0xcf,0xea,0x41,0x41,0x40,0xde,0x5d,0xae,0x22,0x23,
        0xb0,0x03,0x61,0xa3,0x96,0x17,0x7a,0x9c,0xb4,0x10,0xff,0x61,0xf2,0x00,0x15,0xad
    };
    /* RFC 4231, test case 1. */
    static const uint8_t tag[32] = {
        0xb0,0x34,0x4c,0x61,0xd8,0xdb,0x38,0x53,0x5c,0xa8,0xaf,0xce,0xaf,0x0b,0xf1,0x2b,
        0x88,0x1d,0xc2,0x00,0xc9,0x83,0x3d,0xa7,0x26,0xe9,0x37,0x6c,0x2e,0x32,0xcf,0xf7
    };
    uint8_t key[20], digest[32];
    memset(key, 0x0b, sizeof(key));
    if (ciel_sha256("abc", 3, digest) || !ciel_crypto_equal(abc, digest, 32) ||
        ciel_hmac_sha256(key, sizeof(key), "Hi There", 8, digest) ||
        !ciel_crypto_equal(tag, digest, 32))
        return 1;
    digest[31] ^= 1;
    if (ciel_crypto_equal(tag, digest, 32))
        return 2;
    ciel_secret_clear(key, sizeof(key));
    return memcmp(key, (uint8_t[20]){0}, sizeof(key)) ? 3 : 0;
}

int main(int argc, char **argv)
{
    int result = vectors();
    if (result)
        return result;
    if (argc == 3 && ciel_crypto_features() != (unsigned)(argv[2][0] - '0'))
        return 10;
    uint8_t bytes[33], previous[33];
    int fd = ciel_open("/dev/urandom");
    if (fd < 0 || ciel_seek(fd, 0) >= 0 || getrandom(NULL, 0, 0) ||
        getrandom(bytes, 1, 2) != CIEL_ERR_INVALID)
        return 11;
    uint32_t n = 42;
    if (ciel_random_bytes(NULL, 0) || ciel_random_bytes(NULL, 1) != CIEL_ERR_INVALID ||
        ciel_random_uniform(0, &n) != CIEL_ERR_INVALID || n != 42)
        return 4;
    const char *source;
    br_prng_seeder seed = br_prng_seeder_system(&source);
    if (!seed || strcmp(source, "ciel"))
        return 5;
    br_hmac_drbg_context rng;
    br_hmac_drbg_init(&rng, &br_sha256_vtable, NULL, 0);
    if (argc == 2) {
        int error = !strcmp(argv[1], "none") ? CIEL_ERR_UNSUPPORTED : CIEL_ERR_IO;
        memset(bytes, 0xaa, sizeof(bytes));
        memcpy(previous, bytes, sizeof(bytes));
        if (ciel_random_bytes(bytes, sizeof(bytes)) != error ||
            memcmp(bytes, previous, sizeof(bytes)) ||
            ciel_random_uniform(10, &n) != error || n != 42 || seed(&rng.vtable) ||
            ciel_read(fd, bytes, 1) >= 0 || getrandom(bytes, 1, GRND_NONBLOCK) != error)
            return 6;
        return 0;
    }
    if (!seed(&rng.vtable) || ciel_random_bytes(previous, sizeof(previous)))
        return 7;
    ciel_secret_clear(&rng, sizeof(rng));
    if (getrandom(bytes, sizeof(bytes), GRND_NONBLOCK) != sizeof(bytes) ||
        ciel_read(fd, previous, sizeof(previous)) != sizeof(previous) ||
        !memcmp(bytes, previous, sizeof(bytes)))
        return 12;
    uint8_t bulk[1024];
    /* Force a reseed even on a rate-limited VirtIO device. */
    for (unsigned i = 0; i < 257; i++)
        if (getrandom(bulk, sizeof(bulk), 0) != 256)
            return 13;
    if (ciel_close(fd) || ciel_random_bytes(bulk, sizeof(bulk)))
        return 13;
    for (unsigned i = 0; i < 10; i++) {
        if (ciel_random_bytes(bytes, sizeof(bytes)) || !memcmp(previous, bytes, sizeof(bytes)))
            return 8;
        memcpy(previous, bytes, sizeof(bytes));
    }
    if (ciel_random_uniform(1, &n) || n || ciel_random_uniform(0x80000001u, &n) ||
        n >= 0x80000001u)
        return 9;
    return 0;
}
