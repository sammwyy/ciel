#include <ciel/heap.h>
#include <ciel/string.h>

/* Private writable PT_LOAD, never part of boot memory. One decode at a
 * time per engine; reset the entire arena on success or failure. */
#ifndef SCRATCH_KIB
#define SCRATCH_KIB 768
#endif
static uint8_t arena[SCRATCH_KIB * 1024] __attribute__((aligned(16)));
static size_t used;

void scratch_reset(void) { used = 0; }

void *kmalloc(size_t size)
{
    if (sizeof(arena) - used < 16 || size > sizeof(arena) - used - 16)
        return NULL;
    uint8_t *p = arena + used + 16;
    ((size_t *)p)[-1] = size;
    used += (size + 31) & ~15u;
    return p;
}

void *krealloc(void *p, size_t size)
{
    if (!p)
        return kmalloc(size);
    size_t old = ((size_t *)p)[-1];
    if (old >= size)
        return p;
    void *q = kmalloc(size);
    if (q)
        memcpy(q, p, old);
    return q;
}

void kfree(void *p) { (void)p; }
