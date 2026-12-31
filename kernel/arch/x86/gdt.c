/* Flat 32-bit global descriptor table.
 *
 * The BIOS loader installs an initial flat GDT; the kernel replaces it
 * with its own code and data segments spanning the full address space.
 * Ciel runs in ring 0 with identity-mapped paging.
 */

#include <arch/platform.h>
#include <arch/apm.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>

typedef struct PACKED {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity; /* limit 19:16 in the low nibble */
    uint8_t  base_high;
} gdt_entry_t;

typedef struct PACKED {
    uint16_t limit;
    uint32_t base;
} gdt_ptr_t;

typedef struct PACKED {
    uint32_t previous, esp0, ss0, esp1, ss1, esp2, ss2;
    uint32_t cr3, eip, eflags, eax, ecx, edx, ebx;
    uint32_t esp, ebp, esi, edi, es, cs, ss, ds, fs, gs;
    uint32_t ldt, trap_iomap;
} tss_t;

static gdt_entry_t gdt[11];
static gdt_ptr_t   gdt_ptr;
static tss_t       bsp_tss;

_Static_assert(sizeof(tss_t) == 104, "i386 TSS size");

static void gdt_set(int index, uint32_t base, uint32_t limit, uint8_t access,
                    uint8_t flags)
{
    gdt[index].limit_low   = (uint16_t)(limit & 0xFFFF);
    gdt[index].base_low    = (uint16_t)(base & 0xFFFF);
    gdt[index].base_mid    = (uint8_t)((base >> 16) & 0xFF);
    gdt[index].access      = access;
    gdt[index].granularity = (uint8_t)(((limit >> 16) & 0x0F) | (flags & 0xF0));
    gdt[index].base_high   = (uint8_t)((base >> 24) & 0xFF);
}

void gdt_init(void)
{
    memset(gdt, 0, sizeof(gdt));

    gdt_set(0, 0, 0, 0, 0);
    gdt_set(1, 0, 0x000FFFFF, 0x9A, 0xC0);
    gdt_set(2, 0, 0x000FFFFF, 0x92, 0xC0);
    gdt_set(3, 0, 0x000FFFFF, 0xFA, 0xC0);
    gdt_set(4, 0, 0x000FFFFF, 0xF2, 0xC0);
    memset(&bsp_tss, 0, sizeof(bsp_tss));
    bsp_tss.ss0 = GDT_KERNEL_DATA;
    bsp_tss.trap_iomap = sizeof(bsp_tss) << 16;
    gdt_set(5, (uint32_t)(uintptr_t)&bsp_tss, sizeof(bsp_tss) - 1,
            0x89, 0);
    gdt_set(6, 0, 0x000FFFFF, 0xF2, 0xC0);
    gdt_set_user_fs(0);

    gdt_ptr.limit = (uint16_t)(sizeof(gdt) - 1);
    gdt_ptr.base  = (uint32_t)(uintptr_t)&gdt;

    __asm__ volatile("lgdt %0\n\t"
                     "movw %1, %%ax\n\t"
                     "movw %%ax, %%ds\n\t"
                     "movw %%ax, %%es\n\t"
                     "movw %%ax, %%fs\n\t"
                     "movw %%ax, %%gs\n\t"
                     "movw %%ax, %%ss\n\t"
                     "ljmp %2, $1f\n"
                     "1:\n"
                     :
                     : "m"(gdt_ptr), "i"(GDT_KERNEL_DATA), "i"(GDT_KERNEL_CODE)
                     : "eax", "memory");
    __asm__ volatile("ltr %%ax" : : "a"(0x28) : "memory");
}

void gdt_set_kernel_stack(uintptr_t top)
{
    bsp_tss.esp0 = (uint32_t)top;
}

void gdt_set_user_tls(uintptr_t top)
{
    gdt_set(6, (uint32_t)top, 0x000FFFFF, 0xF2, 0xC0);
}

void gdt_set_user_fs(uintptr_t base)
{
    gdt_set(GDT_USER_FS >> 3, base, 0x000FFFFF, 0xF2, 0xC0);
}

/* APM 1.2 requires consecutive CPL0 descriptors, with byte limits. */
void gdt_apm(const boot_apm_t *bios)
{
    if (!bios) {
        memset(gdt + 7, 0, 3 * sizeof(*gdt));
        return;
    }
    gdt_set(7, bios->code32 << 4, bios->length32 - 1, 0x9a, 0x40);
    gdt_set(8, bios->code16 << 4, bios->length16 - 1, 0x9a, 0);
    gdt_set(9, bios->data << 4, bios->data_length - 1, 0x92, 0x40);
}

/* The flat model is identical for every core, so an SMP application
 * processor just loads this same GDT rather than building its own. */
const void *gdt_pointer(void)
{
    return &gdt_ptr;
}
