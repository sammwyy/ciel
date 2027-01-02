/* CPUID helpers plus machine reset / power-off. */

#include <arch/platform.h>
#include <ciel/device/battery.h>
#include <arch/io.h>
#include <arch/memory.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/errors.h>
#include <uapi/ciel/session.h>

static inline void cpuid(uint32_t leaf, uint32_t *a, uint32_t *b, uint32_t *c,
                         uint32_t *d)
{
    __asm__ volatile("cpuid"
                     : "=a"(*a), "=b"(*b), "=c"(*c), "=d"(*d)
                     : "a"(leaf), "c"(0));
}

void cpu_vendor_string(char *out, size_t size)
{
    uint32_t a, b, c, d;
    char     buf[13];

    cpuid(0, &a, &b, &c, &d);
    memcpy(buf + 0, &b, 4);
    memcpy(buf + 4, &d, 4);
    memcpy(buf + 8, &c, 4);
    buf[12] = '\0';
    strlcpy(out, buf, size);
}

void cpu_brand_string(char *out, size_t size)
{
    uint32_t a, b, c, d;
    char     buf[49];

    cpuid(0x80000000u, &a, &b, &c, &d);
    if (a < 0x80000004u) {
        cpu_vendor_string(out, size);
        return;
    }
    for (int i = 0; i < 3; i++) {
        cpuid(0x80000002u + (uint32_t)i, &a, &b, &c, &d);
        memcpy(buf + i * 16 + 0, &a, 4);
        memcpy(buf + i * 16 + 4, &b, 4);
        memcpy(buf + i * 16 + 8, &c, 4);
        memcpy(buf + i * 16 + 12, &d, 4);
    }
    buf[48] = '\0';

    /* Intel pads the brand string with leading spaces. */
    const char *p = buf;
    while (*p == ' ')
        p++;
    strlcpy(out, p, size);
}

void cpu_cache_info(uint32_t *l1d_kib, uint32_t *l1i_kib, uint32_t *l2_kib,
                    uint32_t *l3_kib, uint32_t *line_bytes)
{
    uint32_t l1d = 0, l1i = 0, l2 = 0, l3 = 0, line = 64;
    uint32_t a, b, c, d;
    cpuid(0, &a, &b, &c, &d);
    uint32_t max_basic = a;
    if (max_basic >= 1) {
        cpuid(1, &a, &b, &c, &d);
        uint32_t cl = ((b >> 8) & 0xffu) * 8u;
        if (cl >= 16 && cl <= 256)
            line = cl;
    }
    /* Intel deterministic cache parameters (leaf 4). */
    if (max_basic >= 4) {
        for (uint32_t sub = 0; sub < 8; sub++) {
            __asm__ volatile("cpuid"
                             : "=a"(a), "=b"(b), "=c"(c), "=d"(d)
                             : "a"(4u), "c"(sub));
            uint32_t type = a & 0x1fu;
            if (!type)
                break;
            uint32_t level = (a >> 5) & 7u;
            uint32_t ways = ((b >> 22) & 0x3ffu) + 1u;
            uint32_t parts = ((b >> 12) & 0x3ffu) + 1u;
            uint32_t lsz = (b & 0xfffu) + 1u;
            uint32_t sets = c + 1u;
            uint32_t kib = (uint32_t)(((uint64_t)ways * parts * lsz * sets) / 1024u);
            if (lsz >= 16 && lsz <= 256)
                line = lsz;
            if (level == 1 && type == 1)
                l1d = kib;
            else if (level == 1 && type == 2)
                l1i = kib;
            else if (level == 2 && type == 3)
                l2 = kib;
            else if (level == 3 && type == 3)
                l3 = kib;
        }
    }
    /* AMD / QEMU extended cache leaves as fallback when leaf 4 is empty. */
    cpuid(0x80000000u, &a, &b, &c, &d);
    uint32_t max_ext = a;
    if (max_ext >= 0x80000005u) {
        cpuid(0x80000005u, &a, &b, &c, &d);
        if (!l1d && (c >> 24))
            l1d = c >> 24;
        if (!l1i && (d >> 24))
            l1i = d >> 24;
        if ((c & 0xffu) >= 16 && (c & 0xffu) <= 256)
            line = c & 0xffu;
    }
    if (max_ext >= 0x80000006u) {
        cpuid(0x80000006u, &a, &b, &c, &d);
        if (!l2 && (c >> 16))
            l2 = c >> 16;
        if (!l3 && (d >> 18))
            l3 = (d >> 18) * 512u;
    }
    if (l1d_kib) *l1d_kib = l1d;
    if (l1i_kib) *l1i_kib = l1i;
    if (l2_kib) *l2_kib = l2;
    if (l3_kib) *l3_kib = l3;
    if (line_bytes) *line_bytes = line;
}

enum {
    CPU_FPU = 1u << 0, CPU_PSE = 1u << 3, CPU_APIC = 1u << 9,
    CPU_TSC = 1u << 4, CPU_MSR = 1u << 5, CPU_PAT = 1u << 16,
    CPU_FXSR = 1u << 24, CPU_SSE = 1u << 25, CPU_SSE2 = 1u << 26,
};

static uint32_t features;
static bool has_rdseed, has_rdrand;
bool arch_erms;
bool arch_avx2;

static bool use_fxsave(void)
{
    return (features & (CPU_FXSR | CPU_SSE)) == (CPU_FXSR | CPU_SSE);
}

/* Standard XSAVE layout: legacy area, 64-byte header, YMM high halves.
 * Do not enable unrelated host features such as AVX-512 or AMX in XCR0. */
static bool avx2_supported(unsigned max_leaf, unsigned leaf1_ecx)
{
    const unsigned xsave_avx = (1u << 26) | (1u << 28);
    if (!use_fxsave() || !(features & CPU_SSE2) || max_leaf < 0xd ||
        (leaf1_ecx & xsave_avx) != xsave_avx)
        return false;
    uint32_t a, b, c, d;
    cpuid(7, &a, &b, &c, &d);
    if (!(b & (1u << 5)))
        return false;
    cpuid(0xd, &a, &b, &c, &d);
    if ((a & 7) != 7)
        return false;
    __asm__ volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0xd), "c"(2));
    return b == 576 && a == FPU_MAX_BYTES - 576;
}

/* Short BSP profiling intervals can include time with PIT interrupts masked. */
uint32_t arch_cycle_sample(void)
{
    if (!(features & CPU_TSC))
        return 0;
    uint32_t lo;
    __asm__ volatile("rdtsc" : "=a"(lo) :: "edx", "memory");
    return lo;
}

bool arch_wc_available(void)
{
    const uint32_t required = CPU_MSR | CPU_PAT | CPU_SSE | CPU_SSE2;
    return (features & required) == required;
}

/* All cores enter here before paging. Slot 4 is unused by the default
 * identity map; preserve every other firmware entry. */
static void init_pat(void)
{
    uint32_t lo, hi, cr0;
    __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(0x277));
    if ((hi & 255) == 1)
        return;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
    uint32_t uncached = (cr0 | (1u << 30)) & ~(1u << 29);
    __asm__ volatile("mov %0,%%cr0; wbinvd" :: "r"(uncached) : "memory");
    __asm__ volatile("wrmsr" :: "c"(0x277), "a"(lo), "d"((hi & ~255u) | 1u) : "memory");
    __asm__ volatile("wbinvd; mov %0,%%cr0" :: "r"(cr0) : "memory");
}

static bool has_cpuid(void)
{
    uint32_t before = eflags_read(), after;
    __asm__ volatile("pushl %1; popfl; pushfl; popl %0; pushl %2; popfl"
                     : "=&r"(after) : "r"(before ^ (1u << 21)), "r"(before) : "cc", "memory");
    return ((before ^ after) & (1u << 21)) != 0;
}

bool arch_has_lapic(void)
{
    return (features & CPU_APIC) != 0;
}

/* Only the BSP services entropy requests. Never execute an unsupported
 * instruction or spin indefinitely waiting for the CPU seed pool. */
int arch_entropy(uint32_t words[8], bool seed)
{
    if (!(seed ? has_rdseed : has_rdrand))
        return CIEL_ERR_UNSUPPORTED;
    for (unsigned i = 0; i < 8; i++) {
        unsigned tries = seed ? 32 : 10;
        for (;;) {
            uint32_t word;
            unsigned char valid;
            if (seed)
                __asm__ volatile("rdseed %0; setc %1" : "=r"(word), "=qm"(valid) :: "cc");
            else
                __asm__ volatile("rdrand %0; setc %1" : "=r"(word), "=qm"(valid) :: "cc");
            if (valid) {
                words[i] = word;
                break;
            }
            if (!--tries)
                return CIEL_AGAIN;
            __asm__ volatile("pause");
        }
    }
    return 0;
}

bool arch_lapic_always_running(void)
{
    uint32_t a, b, c, d;
    cpuid(0, &a, &b, &c, &d);
    if (a < 6)
        return false;
    cpuid(6, &a, &b, &c, &d);
    return (a & (1u << 2)) != 0; /* ARAT: survives idle power states. */
}

bool arch_pixel_simd(void)
{
    if (!use_fxsave() || !(features & CPU_SSE2))
        return false;
    /* A display ioctl can arrive with lazy FPU switching still armed. */
    uint32_t cr0;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
    return !(cr0 & (1u << 3));
}

bool arch_cpu_init(bool bootstrap)
{
    uint32_t a, b, c, d;
    if (!has_cpuid())
        return false;
    cpuid(0, &a, &b, &c, &d);
    if (a < 1)
        return false;
    unsigned max_leaf = a;
    if (bootstrap && a >= 7) {
        cpuid(7, &a, &b, &c, &d);
        arch_erms = (b & (1u << 9)) != 0;
        has_rdseed = (b & (1u << 18)) != 0;
    }
    cpuid(1, &a, &b, &c, &d);
    if ((d & (CPU_FPU | CPU_PSE)) != (CPU_FPU | CPU_PSE))
        return false;
    if (bootstrap) {
        features = d;
        has_rdrand = (c & (1u << 30)) != 0;
    } else if ((features ^ d) & (CPU_FXSR | CPU_SSE | CPU_SSE2 | CPU_APIC | CPU_MSR | CPU_PAT))
        return false;

    if (bootstrap)
        arch_avx2 = avx2_supported(max_leaf, c);
    else if (arch_avx2 && !avx2_supported(max_leaf, c))
        return false;
    if (arch_wc_available())
        init_pat();
    uint32_t cr0;
    __asm__ volatile("movl %%cr0, %0" : "=r"(cr0));
    cr0 &= ~((1u << 2) | (1u << 3)); /* EM, TS */
    cr0 |= (1u << 1) | (1u << 5);    /* MP, native x87 exceptions */
    __asm__ volatile("movl %0, %%cr0" : : "r"(cr0));

    __asm__ volatile("fninit");
    if (use_fxsave()) {
        uint32_t cr4;
        __asm__ volatile("movl %%cr4, %0" : "=r"(cr4));
        cr4 |= (1u << 9) | (1u << 10); /* OSFXSR, OSXMMEXCPT */
        if (arch_avx2)
            cr4 |= 1u << 18; /* OSXSAVE */
        __asm__ volatile("movl %0, %%cr4" : : "r"(cr4));
        if (arch_avx2)
            __asm__ volatile("xsetbv" :: "c"(0), "a"(7), "d"(0) : "memory");
        uint32_t mxcsr = 0x1f80;
        __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
    }
    return true;
}

const char *arch_fpu_name(void)
{
    if (!use_fxsave())
        return "x87 (FNSAVE)";
    if (arch_avx2)
        return "AVX2 (XSAVE)";
    return features & CPU_SSE2 ? "SSE2 (FXSAVE)" : "SSE (FXSAVE)";
}

size_t arch_fpu_size(void)
{
    return arch_avx2 ? FPU_MAX_BYTES : use_fxsave() ? 512 : 108;
}

void arch_fpu_reset_image(void *zeroed)
{
    uint32_t *words = zeroed;
    words[0] = 0x037f;
    if (arch_avx2)
        words[512 / 4] = 7; /* XSTATE_BV: initialized x87, SSE and YMM. */
    if (use_fxsave())
        words[6] = 0x1f80;
    else
        words[2] = 0xffff; /* Full x87 tag word: all eight registers empty. */
}

void arch_fpu_save(void *image)
{
    if (arch_avx2)
        __asm__ volatile("xsave (%0)" :: "r"(image), "a"(7), "d"(0) : "memory");
    else if (use_fxsave())
        __asm__ volatile("fxsave (%0)" : : "r"(image) : "memory");
    else
        __asm__ volatile("fnsave (%0)" : : "r"(image) : "memory");
}

void arch_fpu_restore(const void *image)
{
    if (arch_avx2)
        __asm__ volatile("xrstor (%0)" :: "r"(image), "a"(7), "d"(0) : "memory");
    else if (use_fxsave())
        __asm__ volatile("fxrstor (%0)" : : "r"(image) : "memory");
    else
        __asm__ volatile("frstor (%0)" : : "r"(image) : "memory");
}

void arch_user_fpu_disable(void)
{
    uint32_t cr0;
    __asm__ volatile("movl %%cr0, %0" : "=r"(cr0));
    cr0 |= 1u << 3; /* TS: user FPU instructions raise #NM. */
    __asm__ volatile("movl %0, %%cr0" : : "r"(cr0) : "memory");
}

void arch_user_fpu_enable(void)
{
    __asm__ volatile("clts" : : : "memory");
}

NORETURN void arch_halt(void)
{
    for (;;)
        __asm__ volatile("cli; hlt");
}

void arch_idle(void)
{
    __asm__ volatile("sti; hlt" : : : "memory");
}

NORETURN void arch_reboot(void)
{
    /* Pulse the keyboard controller reset line, then fall back to a triple
     * fault by loading a null IDT and issuing an interrupt. */
    uint8_t status;
    do {
        status = inb(0x64);
        if (status & 0x01)
            (void)inb(0x60);
    } while (status & 0x02);
    outb(0x64, 0xFE);

    for (volatile int i = 0; i < 1000000; i++)
        ;

    struct PACKED {
        uint16_t limit;
        uint32_t base;
    } null_idt = { 0, 0 };
    __asm__ volatile("lidt %0; int $0x03" : : "m"(null_idt));
    arch_halt();
}

NORETURN void arch_shutdown(void)
{
    battery_poweroff();
    /* ACPI shutdown ports understood by QEMU (and Bochs). */
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
    arch_halt();
}
