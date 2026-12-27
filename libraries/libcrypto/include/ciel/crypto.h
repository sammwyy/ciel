#pragma once
#include <stddef.h>
#include <stdint.h>

/* Zero on success, negative Ciel error with output untouched on failure. */
int ciel_random_bytes(void *out, size_t length);
int ciel_random_uniform(uint32_t upper_exclusive, uint32_t *out);

/* Compare fixed-length values without exiting on the first mismatch. */
int ciel_crypto_equal(const void *a, const void *b, size_t length);
void ciel_secret_clear(void *data, size_t length);
