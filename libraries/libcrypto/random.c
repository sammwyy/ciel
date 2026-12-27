#include <bearssl.h>
#include <ciel/api.h>
#include <ciel/crypto.h>

/* A pending DMA completion or an exhausted CPU seed pool is transient.
 * Sleep between attempts instead of blocking other processes on the BSP. */
static int read_seed(uint8_t seed[32])
{
    for (unsigned delay = 1; ; delay *= 2) {
        int status = ciel_device_entropy(seed);
        if (status != CIEL_AGAIN)
            return status;
        if (delay > 32)
            return CIEL_ERR_TIMEOUT;
        status = ciel_wait_many(NULL, 0, delay);
        if (status < 0)
            return status;
    }
}

/* This replaces BearSSL's host-specific sysrng.c, including for TLS. */
static int seed_engine(const br_prng_class **ctx)
{
    uint8_t seed[32];
    int status = read_seed(seed);
    if (!status)
        (*ctx)->update(ctx, seed, sizeof(seed));
    ciel_secret_clear(seed, sizeof(seed));
    return !status;
}

br_prng_seeder br_prng_seeder_system(const char **name)
{
    if (name)
        *name = "ciel";
    return seed_engine;
}

static int start(br_hmac_drbg_context *rng)
{
    uint8_t seed[32];
    int status = read_seed(seed);
    if (!status)
        br_hmac_drbg_init(rng, &br_sha256_vtable, seed, sizeof(seed));
    ciel_secret_clear(seed, sizeof(seed));
    return status;
}

int ciel_random_bytes(void *out, size_t length)
{
    if (!length)
        return 0;
    if (!out)
        return CIEL_ERR_INVALID;
    br_hmac_drbg_context rng;
    int status = start(&rng);
    if (status)
        return status;
    uint8_t *p = out;
    while (length) {
        /* HMAC_DRBG permits 2^19 bits per generate request. */
        size_t n = length > 65536 ? 65536 : length;
        br_hmac_drbg_generate(&rng, p, n);
        p += n;
        length -= n;
    }
    ciel_secret_clear(&rng, sizeof(rng));
    return 0;
}

int ciel_random_uniform(uint32_t upper, uint32_t *out)
{
    if (!upper || !out)
        return CIEL_ERR_INVALID;
    br_hmac_drbg_context rng;
    int status = start(&rng);
    if (status)
        return status;
    /* Discard the incomplete interval so all residues occur equally often. */
    uint32_t minimum = (0u - upper) % upper, value;
    do {
        br_hmac_drbg_generate(&rng, &value, sizeof(value));
    } while (value < minimum);
    *out = value % upper;
    ciel_secret_clear(&rng, sizeof(rng));
    return 0;
}
