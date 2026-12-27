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
    if (ciel_sha256("abc", 3, digest) || !ciel_crypto_equal(abc, digest, 32))
        return 1;
    if (ciel_hmac_sha256(key, sizeof(key), "Hi There", 8, digest) ||
        !ciel_crypto_equal(tag, digest, 32))
        return 33;
    digest[31] ^= 1;
    if (ciel_crypto_equal(tag, digest, 32))
        return 2;
    ciel_secret_clear(key, sizeof(key));
    return memcmp(key, (uint8_t[20]){0}, sizeof(key)) ? 3 : 0;
}

static int records(void)
{
    /* NIST GCM empty message, all-zero AES-128 key and 96-bit IV. */
    static const uint8_t empty[16] = {
        0x58,0xe2,0xfc,0xce,0xfa,0x7e,0x30,0x61,0x36,0x7f,0x1d,0x57,0xa4,0xe7,0x45,0x5a
    };
    uint8_t sealed[16];
    if (ciel_aead_seal(CIEL_AES_128_GCM, (uint8_t[16]){0}, (uint8_t[12]){0},
                       NULL, 0, NULL, 0, sealed) || memcmp(sealed, empty, 16))
        return 31;
    /* RFC 5869 case 1, and multi-block PBKDF2 and AEAD reference outputs
     * cross-checked with Python hashlib and cryptography. */
    static const uint8_t hkdf[] =
        "\x3c\xb2\x5f\x25\xfa\xac\xd5\x7a\x90\x43\x4f\x64\xd0\x36\x2f\x2a"
        "\x2d\x2d\x0a\x90\xcf\x1a\x5a\x4c\x5d\xb0\x2d\x56\xec\xc4\xc5\xbf"
        "\x34\x00\x72\x08\xd5\xb8\x87\x18\x58\x65";
    static const uint8_t derived[] =
        "\xae\x4d\x0c\x95\xaf\x6b\x46\xd3\x2d\x0a\xdf\xf9\x28\xf0\x6d\xd0"
        "\x2a\x30\x3f\x8e\xf3\xc2\x51\xdf\xd6\xe2\xd8\x5a\x95\x47\x4c\x43"
        "\x83\x06\x51\xaf\xcb\x5c\x86\x2f";
    uint8_t key[32], salt[13], info[10], out[42];
    memset(key, 11, 22);
    for (unsigned i = 0; i < sizeof(salt); i++) salt[i] = i;
    for (unsigned i = 0; i < sizeof(info); i++) info[i] = 240+i;
    if (ciel_hkdf_sha256(key, 22, salt, 13, info, 10, out, 42) || memcmp(out, hkdf, 42) ||
        !ciel_hkdf_sha256(key, 22, NULL, 0, NULL, 0, out, 8161))
        return 14;
    if (ciel_pbkdf2_sha256("password", 8, "salt", 4, 2, out, 40) || memcmp(out, derived, 40) ||
        !ciel_pbkdf2_sha256("password", 8, "salt", 4, 0, out, 40))
        return 15;
    static const uint8_t expected[][37] = {
        "\xce\xa7\x40\x3d\x4d\x60\x6b\x6e\x07\x4e\xc5\xd3\xba\xf3\x9d\x18"
        "\x72\x60\x03\xca\x37\x38\x07\x48\x1d\x2c\x63\x24\x2a\xc2\x74\x03\x88\xfd\xe1\x11\x3a",
        "\x9f\x07\xe7\xbe\x55\x51\x38\x7a\x98\xba\x97\x7c\x73\x2d\x08\x0d"
        "\xcb\x0f\x29\xa0\x48\x04\x22\xaf\x2a\x0e\x07\xed\x1e\x30\x3f\xbb\x00\xea\xd9\x3d\x5b"
    };
    uint8_t nonce[12] = {0}, zero[21] = {0};
    memset(key, 0, sizeof(key));
    for (unsigned alg = 1; alg <= 2; alg++) {
        memset(out, 0, 21);
        if (ciel_aead_seal(alg, key, nonce, "ciel", 4, out, 21, out+21) ||
            memcmp(out, expected[alg-1], 37) ||
            ciel_aead_open(alg, key, nonce, "ciel", 4, out, 21, out+21) || memcmp(out, zero, 21))
            return 16 + alg;
        memcpy(out, expected[alg-1], 37);
        out[0] ^= 1;
        if (ciel_aead_open(alg, key, nonce, "ciel", 4, out, 21, out+21) != CIEL_ERR_ACCESS ||
            memcmp(out, zero, 21))
            return 18 + alg;
    }
    return 0;
}

static int incremental(void)
{
    static const uint8_t expected[64] = {
        0xdd,0xaf,0x35,0xa1,0x93,0x61,0x7a,0xba,0xcc,0x41,0x73,0x49,0xae,0x20,0x41,0x31,
        0x12,0xe6,0xfa,0x4e,0x89,0xa9,0x7e,0xa2,0x0a,0x9e,0xee,0xe6,0x4b,0x55,0xd3,0x9a,
        0x21,0x92,0x99,0x2a,0x27,0x4f,0xc1,0xa8,0x36,0xba,0x3c,0x23,0xa3,0xfe,0xeb,0xbd,
        0x45,0x4d,0x44,0x23,0x64,0x3c,0xe8,0x0e,0x2a,0x9a,0xc9,0x4f,0xa5,0x4c,0xa4,0x9f
    };
    uint8_t out[64];
    ciel_hash_t ctx;
    if (ciel_hash_init(&ctx, 512) || ciel_hash_update(&ctx, "a", 1) ||
        ciel_hash_update(&ctx, "bc", 2) || !ciel_hash_finish(&ctx, out, 63) ||
        ciel_hash_finish(&ctx, out, sizeof(out)) || memcmp(out, expected, 64) ||
        !ciel_hash_update(&ctx, "x", 1))
        return 32;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "preempt")) {
        for (unsigned i = 0; i < 4096; i++) {
            int status = vectors();
            if (status)
                return status;
        }
        return 0;
    }
    int result = vectors();
    if (!result)
        result = incremental();
    if (!result)
        result = records();
    if (result)
        return result;
#ifdef SHARED_CRYPTO
    if (argc == 2 && !strcmp(argv[1], "tpm")) {
        ciel_sealed_key_t sealed;
        uint8_t auth[32], key[32], output[32];
        if (ciel_random_bytes(auth, 32) || ciel_random_bytes(key, 32))
            return 21;
        if (ciel_tpm_seal(auth, key, &sealed))
            return 22;
        if (ciel_tpm_unseal(auth, &sealed, output) || memcmp(output, key, 32))
            return 23;
        auth[1] ^= 1;
        memset(output, 0, 32);
        if (ciel_tpm_unseal(auth, &sealed, output) != CIEL_ERR_ACCESS ||
            memcmp(output, (uint8_t[32]){0}, 32))
            return 24;
        auth[1] ^= 1;
        sealed.bytes[5] ^= 1;
        if (!ciel_tpm_unseal(auth, &sealed, output))
            return 25;
    }
    return 0;
#else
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
#endif
}
