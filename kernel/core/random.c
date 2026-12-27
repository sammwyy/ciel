#include <ciel/core/digest.h>
#include <ciel/device/entropy.h>
#include <uapi/ciel/errors.h>
#include <bearssl.h>

/* Serialized on the BSP, never called in an interrupt. A failed reseed
 * cannot reset the budget or make an unseeded generator available. */
int kernel_random(void *out, size_t n)
{
    static br_hmac_drbg_context rng;
    static unsigned remaining;
    if (!n)
        return 0;
    if (!out || n > 1024)
        return CIEL_ERR_INVALID;
    if (remaining < n) {
        uint8_t seed[32];
        int result = device_entropy(seed);
        if (!result) {
            if (rng.vtable)
                br_hmac_drbg_update(&rng, seed, sizeof(seed));
            else
                br_hmac_drbg_init(&rng, &br_sha256_vtable, seed, sizeof(seed));
            remaining = 65536;
        }
        secret_clear(seed, sizeof(seed));
        if (result)
            return result;
    }
    br_hmac_drbg_generate(&rng, out, n);
    remaining -= n;
    return (int)n;
}
