#include <ciel/api.h>
#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

static unsigned pattern(unsigned page, unsigned i)
{
    if (!(page % 5))
        return i * 2654435761u;
    return page ^ ((page % 23) ? (i & 15) : i / 64);
}

int main(void)
{
    enum { PAGE = 4096, SPAN = 4096 * 1024 };
    volatile unsigned *p = mmap(NULL, SPAN, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED)
        return 1;
    ciel_system_info_t before, after;
    unsigned pages = 0;
    while (pages < SPAN / PAGE) {
        if (ciel_sysinfo(&before))
            return 2;
        if (before.memory_free_kib < 288)
            break;
        for (unsigned i = 0; i < PAGE / 4; i++)
            p[pages * (PAGE / 4) + i] = pattern(pages, i);
        pages++;
    }
    if (pages < 24 || pages == SPAN / PAGE)
        return 3;
    for (unsigned i = 0; i < 512; i++) {
        usleep(1000);
        if (ciel_sysinfo(&after))
            return 4;
        if (after.memory_free_kib >= before.memory_free_kib + 64)
            break;
    }
    printf("pressure: %u -> %u KiB free, %u pages\n",
           before.memory_free_kib, after.memory_free_kib, pages);
    if (after.memory_free_kib < before.memory_free_kib + 64)
        return 5;
    if (munmap((void *)(p + PAGE / 4), PAGE))
        return 6;
    for (unsigned n = 0; n < pages; n++) {
        if (n == 1)
            continue;
        for (unsigned i = 0; i < PAGE / 4; i++)
            if (p[n * (PAGE / 4) + i] != pattern(n, i))
                return 7;
    }
    return munmap((void *)p, SPAN);
}
