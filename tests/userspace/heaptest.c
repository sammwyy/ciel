#include <ciel/api.h>
#include <errno.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

int main(void)
{
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS;
    const unsigned span = 16 * 1024 * 1024;
    ciel_memory_info_t before, after;
    if (ciel_process_memory(ciel_getpid(), &before))
        return 1;
    unsigned char *a = mmap(NULL, span, PROT_READ | PROT_WRITE, flags, -1, 0);
    unsigned char *b = mmap(NULL, 4096, PROT_READ, flags, -1, 0);
    if (a == MAP_FAILED || b == MAP_FAILED || *b || a[span - 1] ||
        ciel_sysinfo((void *)b) != -1 || ciel_sysinfo((void *)a) ||
        munmap(a + 1, 4096) == 0 || munmap((void *)main, 4096) == 0)
        return 2;
    a[span - 1] = 91;
    a[4096] = 37;
    if (munmap(a + 4096, 4096) || ciel_sysinfo((void *)(a + 4096)) != -1 ||
        a[span - 1] != 91 || *b || munmap(a, span) || munmap(b, 4096))
        return 3;
    void *legacy = ciel_resize_arena(4096);
    char *large = calloc(1024, 512);
    if (!legacy || !large || legacy == large || large[524287])
        return 4;
    memcpy(large, "held", 5);
    if (realloc(large, SIZE_MAX) || errno != ENOMEM || strcmp(large, "held") ||
        calloc(0x80000000u, 2) || errno != ENOMEM)
        return 5;
    free(large);
    ciel_resize_arena(0);
    unsigned char *slots[60];
    for (unsigned i = 0; i < 60; i++) {
        size_t align = 16u << (i % 10);
        if (posix_memalign((void **)&slots[i], align, 17 + i) ||
            (uintptr_t)slots[i] % align)
            return 6;
        size_t capacity = malloc_usable_size(slots[i]);
        if (capacity < 17 + i)
            return 9;
        memset(slots[i], i, capacity);
    }
    for (unsigned i = 0; i < 60; i += 2)
        free(slots[i]);
    for (unsigned i = 1; i < 60; i += 2) {
        size_t capacity = malloc_usable_size(slots[i]);
        unsigned char *p = realloc(slots[i], 7000);
        if (!p || p[capacity - 1] != i || realloc(p, 16) != p || *p != i)
            return 7;
        free(p);
    }
    if (ciel_process_memory(ciel_getpid(), &after) ||
        after.private_kib > before.private_kib + 32)
        return 8;
    return 0;
}
