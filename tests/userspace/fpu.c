#include <ciel/syscall.h>

void _start(void)
{
    unsigned features, initial = 0, after = ~0u, leaf = 1;
    __asm__ volatile("cpuid" : "=d"(features), "+a"(leaf) : : "ebx", "ecx");
    int sse = (features & (3u << 24)) == (3u << 24);
    unsigned short control, restored, dirty = 0x077f;
    __asm__ volatile("fnstcw %0; fldcw %1; fld1" : "=m"(control) : "m"(dirty));
    if (sse)
        __asm__ volatile("movss %%xmm1,%0; xorps %%xmm1,%%xmm1; cmpeqps %%xmm1,%%xmm1"
                         : "=m"(initial));
    for (volatile unsigned i = 0; i < 5000000; i++)
        ;
    int one;
    if (sse)
        __asm__ volatile("movss %%xmm1,%0" : "=m"(after));
    __asm__ volatile("fnstcw %0; fistpl %1" : "=m"(restored), "=m"(one));
    int failed = control != 0x037f || restored != dirty || initial || after != ~0u || one != 1;
    __asm__ volatile("int $0x80" : : "a"(CIEL_SYS_EXIT), "b"(failed)
                     : "memory");
    for (;;)
        ;
}
