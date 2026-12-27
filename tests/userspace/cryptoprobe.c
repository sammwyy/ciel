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

static int more_hashes(void)
{
    static const uint8_t sha3[] =
        "\x3a\x98\x5d\xa7\x4f\xe2\x25\xb2\x04\x5c\x17\x2d\x6b\xd3\x90\xbd"
        "\x85\x5f\x08\x6e\x3e\x9d\x52\x5b\x46\xbf\xe2\x45\x11\x43\x15\x32";
    /* Cross-checked against hashlib and libargon2. */
    static const uint8_t blake[] =
        "\x03\x30\x53\x1d\x09\x73\x55\xa3\xf7\x2e\x80\xd5\x5c\x12\x45\xcc"
        "\xf7\x9f\x17\x04\x43\x1c\x6e\x38\x87\x93\x83\x20\x44\x2c\x23\xc0";
    static const uint8_t argon[] =
        "\xa5\x0e\x21\x8e\xe6\x4d\x2c\x5d\x71\x31\x4d\x41\x3f\xd2\x88\x61"
        "\x9b\x7a\xa2\x31\x02\xb6\x29\xae\x2b\xf8\x9f\xe7\x03\x7f\x32\x56";
    uint8_t out[32];
    if (ciel_sha3("abc", 3, out, 32) || memcmp(out, sha3, 32) ||
        ciel_sha3(NULL, 0, out, 31) != CIEL_ERR_INVALID ||
        ciel_blake2b("abc", 3, "key", 3, out, 32) || memcmp(out, blake, 32) ||
        ciel_blake2b(NULL, 0, NULL, 1, out, 32) != CIEL_ERR_INVALID)
        return 34;
    unsigned size = 31 * 1024;
    uint8_t *work = ciel_resize_arena(size);
    if (!work || ciel_argon2id("password", 8, "somesalt", 8, 31, 2, 2, work, size-1, out)
                 != CIEL_ERR_NO_MEMORY || memcmp(out, blake, 32) ||
        ciel_argon2id("password", 8, "somesalt", 8, 31, 2, 2, work, size, out) ||
        memcmp(out, argon, 32))
        return 35;
    for (unsigned i = 0; i < 24 * 1024; i++)
        if (work[i])
            return 36;
    ciel_resize_arena(0);
    return 0;
}

static int curves(void)
{
    /* RFC 8032 section 7.1, test 1. */
    static const uint8_t seed[] =
        "\x9d\x61\xb1\x9d\xef\xfd\x5a\x60\xba\x84\x4a\xf4\x92\xec\x2c\xc4"
        "\x44\x49\xc5\x69\x7b\x32\x69\x19\x70\x3b\xac\x03\x1c\xae\x7f\x60";
    static const uint8_t pk[] =
        "\xd7\x5a\x98\x01\x82\xb1\x0a\xb7\xd5\x4b\xfe\xd3\xc9\x64\x07\x3a"
        "\x0e\xe1\x72\xf3\xda\xa6\x23\x25\xaf\x02\x1a\x68\xf7\x07\x51\x1a";
    static const uint8_t sig[] =
        "\xe5\x56\x43\x00\xc3\x60\xac\x72\x90\x86\xe2\xcc\x80\x6e\x82\x8a"
        "\x84\x87\x7f\x1e\xb8\xe5\xd9\x74\xd8\x73\xe0\x65\x22\x49\x01\x55"
        "\x5f\xb8\x82\x15\x90\xa3\x3b\xac\xc6\x1e\x39\x70\x1c\xf9\xb4\x6b"
        "\xd2\x5b\xf5\xf0\x59\x5b\xbe\x24\x65\x51\x41\x43\x8e\x7a\x10\x0b";
    uint8_t key[32], s[64];
    if (ciel_ed25519_public(seed, key) || memcmp(key, pk, 32) ||
        ciel_ed25519_sign(seed, NULL, 0, s) || memcmp(s, sig, 64) ||
        ciel_ed25519_verify(pk, NULL, 0, sig) ||
        ciel_ed25519_verify(pk, "x", 1, sig) != CIEL_ERR_ACCESS ||
        ciel_ed25519_verify((uint8_t[32]){1}, NULL, 0, sig) != CIEL_ERR_ACCESS)
        return 37;
    /* RFC 7748 section 6.1. */
    static const uint8_t alice[] =
        "\x77\x07\x6d\x0a\x73\x18\xa5\x7d\x3c\x16\xc1\x72\x51\xb2\x66\x45"
        "\xdf\x4c\x2f\x87\xeb\xc0\x99\x2a\xb1\x77\xfb\xa5\x1d\xb9\x2c\x2a";
    static const uint8_t alice_public[] =
        "\x85\x20\xf0\x09\x89\x30\xa7\x54\x74\x8b\x7d\xdc\xb4\x3e\xf7\x5a"
        "\x0d\xbf\x3a\x0d\x26\x38\x1a\xf4\xeb\xa4\xa9\x8e\xaa\x9b\x4e\x6a";
    static const uint8_t bob_public[] =
        "\xde\x9e\xdb\x7d\x7b\x7d\xc1\xb4\xd3\x5b\x61\xc2\xec\xe4\x35\x37"
        "\x3f\x83\x43\xc8\x5b\x78\x67\x4d\xad\xfc\x7e\x14\x6f\x88\x2b\x4f";
    static const uint8_t shared[] =
        "\x4a\x5d\x9d\x5b\xa4\xce\x2d\xe1\x72\x8e\x3b\xf4\x80\x35\x0f\x25"
        "\xe0\x7e\x21\xc9\x47\xd1\x9e\x33\x76\xf0\x9b\x3c\x1e\x16\x17\x42";
    if (ciel_x25519_public(alice, key) || memcmp(key, alice_public, 32) ||
        ciel_x25519(alice, bob_public, key) || memcmp(key, shared, 32) ||
        ciel_x25519(alice, (uint8_t[32]){0}, key) != CIEL_ERR_ACCESS || memcmp(key, shared, 32))
        return 38;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "extended")) {
        int status = more_hashes();
        return status ? status : curves();
    }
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
        if (ciel_tpm_seal_pcr(auth, key, &sealed, 1) != CIEL_ERR_UNSUPPORTED)
            return 26;
    }
    if (argc == 2 && !strcmp(argv[1], "policy")) {
        ciel_sealed_key_t sealed;
        uint8_t auth[32], key[32], output[32] = {0};
        unsigned mask = (1u << 0) | (1u << 7) | (1u << 16);
        if (ciel_random_bytes(auth, 32) || ciel_random_bytes(key, 32))
            return 40;
        if (ciel_tpm_seal_pcr(auth, key, &sealed, 0) != CIEL_ERR_INVALID ||
            ciel_tpm_seal_pcr(auth, key, &sealed, 1u << 24) != CIEL_ERR_INVALID)
            return 41;
        if (ciel_tpm_seal_pcr(auth, key, &sealed, mask))
            return 42;
        if (!ciel_tpm_unseal(auth, &sealed, output) ||
            ciel_tpm_unseal_pcr(auth, &sealed, output, 1) != CIEL_ERR_ACCESS)
            return 43;
        auth[0] ^= 1;
        if (ciel_tpm_unseal_pcr(auth, &sealed, output, mask) != CIEL_ERR_ACCESS ||
            memcmp(output, (uint8_t[32]){0}, 32))
            return 44;
        auth[0] ^= 1;
        if (ciel_tpm_unseal_pcr(auth, &sealed, output, mask) || memcmp(output, key, 32))
            return 45;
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
