#pragma once
#include <ciel/types.h>
#include <uapi/ciel/tpm.h>

void tpm_init(unsigned method);
int tpm_entropy(uint8_t seed[32]);
int tpm_protect(bool seal, const uint8_t auth[32], uint8_t key[32], ciel_sealed_key_t *blob,
                unsigned pcrs);
