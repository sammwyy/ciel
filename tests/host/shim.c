/* Host-side kernel services used by the portable filesystem tests. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ciel/fs/vfs.h>
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>

/* Heap */

static size_t live_allocations;

void *kmalloc(size_t size)
{
    live_allocations++;
    return malloc(size ? size : 1);
}

void *kcalloc(size_t count, size_t size)
{
    live_allocations++;
    return calloc(count ? count : 1, size ? size : 1);
}

void *krealloc(void *ptr, size_t size)
{
    if (!ptr)
        live_allocations++;
    return realloc(ptr, size ? size : 1);
}

void kfree(void *ptr)
{
    if (ptr)
        live_allocations--;
    free(ptr);
}

size_t host_live_allocations(void)
{
    return live_allocations;
}

void *pmm_alloc_frame(void) { return kmalloc(PAGE_SIZE); }
void pmm_free_frame(void *frame) { kfree(frame); }
uint64_t pmm_free_bytes(void) { return 16 * 1024 * 1024; }

void heap_get_stats(heap_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->heap_total = 64u * 1024 * 1024;
    out->heap_used  = live_allocations * 64;
    out->heap_free  = out->heap_total - out->heap_used;
}

/* Clock */

static uint32_t fake_clock = 1000;

uint32_t fs_clock_ms(void)
{
    return fake_clock += 5;
}

/* Logging and panics */

void klog(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    if (getenv("CIEL_TEST_VERBOSE"))
        vfprintf(stderr, fmt, ap);
    va_end(ap);
}

void panic(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "\nPANIC: ");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    abort();
}
