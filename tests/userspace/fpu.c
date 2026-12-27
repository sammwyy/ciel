#include <ciel/syscall.h>

void _start(void)
{
    unsigned features, ext, initial = 0, after = ~0u, leaf = 1;
    __asm__ volatile("cpuid" : "=d"(features), "=c"(ext), "+a"(leaf) : : "ebx");
    int sse = (features & (3u << 24)) == (3u << 24);
    int avx = (ext & (3u << 27)) == (3u << 27);
    unsigned before[8], result[8], pattern[8];
    if (avx) {
        unsigned mask;
        __asm__ volatile("xgetbv" : "=a"(mask) : "c"(0) : "edx");
        avx = (mask & 6) == 6;
    }
    if (avx) {
        for (unsigned i = 0; i < 8; i++)
            pattern[i] = 0xa5530000u + i;
        __asm__ volatile("vmovdqu %%ymm2,%0; vmovdqu %1,%%ymm2"
                         : "=m"(before) : "m"(pattern));
    }
    unsigned short control, restored, dirty = 0x077f;
    __asm__ volatile("fnstcw %0; fldcw %1; fld1" : "=m"(control) : "m"(dirty));
    if (sse)
        __asm__ volatile("movss %%xmm1,%0; xorps %%xmm1,%%xmm1; cmpeqps %%xmm1,%%xmm1"
                         : "=m"(initial));
    /* Force a scheduler round trip even on a fast KVM host. */
    unsigned wait = CIEL_SYS_WAIT_MANY;
    __asm__ volatile("int $0x80" : "+a"(wait) : "b"(0), "c"(0), "d"(2) : "memory");
    for (volatile unsigned i = 0; i < 5000000; i++)
        ;
    int one;
    if (sse)
        __asm__ volatile("movss %%xmm1,%0" : "=m"(after));
    __asm__ volatile("fnstcw %0; fistpl %1" : "=m"(restored), "=m"(one));
    int failed = control != 0x037f || restored != dirty || initial || after != ~0u || one != 1;
    if (avx) {
        __asm__ volatile("vmovdqu %%ymm2,%0" : "=m"(result));
        for (unsigned i = 0; i < 8; i++)
            failed |= before[i] != 0 || result[i] != pattern[i];
    }
    __asm__ volatile("int $0x80" : : "a"(CIEL_SYS_EXIT), "b"(failed)
                     : "memory");
    for (;;)
        ;
}
