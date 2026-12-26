#pragma once
#include <stddef.h>
/* Private freestanding hooks required by the vendored decoder ports. */
void *kmalloc(size_t size);
void *krealloc(void *p, size_t size);
void kfree(void *p);
void scratch_reset(void);
