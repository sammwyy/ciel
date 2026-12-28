#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
/* Scalar counts, not bytes. Output also serves as decomposition workspace:
 * pass NULL to measure the required capacity. Buffers must not overlap.
 * SIZE_MAX indicates an invalid scalar or insufficient space. */
enum { CIEL_NFD, CIEL_NFC };
size_t ciel_normalize(const uint32_t *src, size_t length, uint32_t *out, size_t capacity, int form);
/* Number of scalars in the first extended grapheme cluster, zero at EOF. */
size_t ciel_grapheme(const uint32_t *src, size_t length);
#ifdef __cplusplus
}
#endif
