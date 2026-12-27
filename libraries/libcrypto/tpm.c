#include <ciel/crypto.h>
#include <ciel/syscall.h>
#include "../libciel/arch/x86/invoke.h"

int ciel_tpm_seal(const uint8_t auth[32], const uint8_t key[32], ciel_sealed_key_t *out)
{
    return invoke(CIEL_SYS_TPM_SEAL, (unsigned)auth, (unsigned)key, (unsigned)out);
}

int ciel_tpm_unseal(const uint8_t auth[32], const ciel_sealed_key_t *blob, uint8_t out[32])
{
    return invoke(CIEL_SYS_TPM_UNSEAL, (unsigned)auth, (unsigned)blob, (unsigned)out);
}

int ciel_tpm_seal_pcr(const uint8_t auth[32], const uint8_t key[32], ciel_sealed_key_t *out,
                      unsigned pcrs)
{
    return invoke4(CIEL_SYS_TPM_SEAL_PCR, (unsigned)auth, (unsigned)key, (unsigned)out, pcrs);
}

int ciel_tpm_unseal_pcr(const uint8_t auth[32], const ciel_sealed_key_t *blob, uint8_t out[32],
                        unsigned pcrs)
{
    return invoke4(CIEL_SYS_TPM_UNSEAL_PCR, (unsigned)auth, (unsigned)blob, (unsigned)out, pcrs);
}
