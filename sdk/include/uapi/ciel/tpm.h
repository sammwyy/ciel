#pragma once
/* Serialized TPM2B_PRIVATE and TPM2B_PUBLIC, padded with zeros. */
typedef struct { unsigned char bytes[512]; } ciel_sealed_key_t;
