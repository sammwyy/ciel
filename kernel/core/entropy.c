#include <arch/platform.h>
#include <ciel/core/digest.h>
#include <ciel/device/entropy.h>
#include <ciel/device/tpm.h>
#include <uapi/ciel/errors.h>
#include <uapi/ciel/session.h>

/* Reject stuck outputs (including the all-ones RDRAND resume failure).
 * Never credit a partial read, even when the other source succeeded. */
static int check(int status, uint32_t words[8])
{
    if (!status) {
        uint32_t different = 0;
        for (unsigned i = 1; i < 8; i++)
            different |= words[i] ^ words[0];
        if (different)
            return 0;
        status = CIEL_ERR_IO;
    }
    secret_clear(words, 32);
    return status;
}

int device_entropy(uint8_t seed[32])
{
    uint32_t input[2][8];
    int rdseed = check(arch_entropy(input[0], true), input[0]);
    int cpu = rdseed ? check(arch_entropy(input[0], false), input[0]) : 0;
    int virtio = check(virtio_entropy((uint8_t *)input[1]), input[1]);
    if (cpu && virtio) {
#ifndef CIEL_HOST
        /* The TPM is a last resort: FIFO transactions cost more than a
         * hardware instruction and should not delay a healthy fast path. */
        int tpm = check(tpm_entropy((uint8_t *)input[0]), input[0]);
        if (!tpm) {
            sha256(input, sizeof(input), seed);
            secret_clear(input, sizeof(input));
            return 0;
        }
        if (tpm != CIEL_ERR_UNSUPPORTED)
            return tpm;
#endif
        if (rdseed == CIEL_AGAIN || cpu == CIEL_AGAIN || virtio == CIEL_AGAIN)
            return CIEL_AGAIN;
        if (rdseed == CIEL_ERR_UNSUPPORTED && cpu == CIEL_ERR_UNSUPPORTED &&
            virtio == CIEL_ERR_UNSUPPORTED)
            return CIEL_ERR_UNSUPPORTED;
        return CIEL_ERR_IO;
    }
    /* Separate fixed slots let either source contribute independently. */
    sha256(input, sizeof(input), seed);
    secret_clear(input, sizeof(input));
    return 0;
}
