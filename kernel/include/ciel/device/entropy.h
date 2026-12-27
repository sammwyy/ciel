#pragma once
#include <ciel/types.h>

/* Nonblocking. Returns a complete seed, never a partial DMA result. */
int device_entropy(uint8_t seed[32]);
int independent_entropy(uint8_t seed[32]);
int virtio_entropy(uint8_t seed[32]);
int kernel_random(void *out, size_t n);
