/* Flat 32-bit global descriptor table.
 *
 * The BIOS loader installs an initial flat GDT; the kernel replaces it
 * with its own code and data segments spanning the full address space.
 * Ciel runs in ring 0 with identity-mapped paging.
 */

#include <arch/acpi.h>
#include <arch/lapic.h>
#include <arch/platform.h>
#include <arch/apm.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/sched/smp.h>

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

typedef struct {
    gdt_entry_t gdt[11];
    gdt_ptr_t   gdt_ptr;
    tss_t       tss;
} cpu_gdt_t;

static cpu_gdt_t  bsp_gdt;
static cpu_gdt_t *cpu_gdts[ACPI_MAX_CPUS];

_Static_assert(sizeof(tss_t) == 104, "i386 TSS size");

static void gdt_set_entry(gdt_entry_t *table, int index, uint32_t base,
                          uint32_t limit, uint8_t access, uint8_t flags)
{
    table[index].limit_low   = (uint16_t)(limit & 0xFFFF);
    table[index].base_low    = (uint16_t)(base & 0xFFFF);
    table[index].base_mid    = (uint8_t)((base >> 16) & 0xFF);
    table[index].access      = access;
    table[index].granularity = (uint8_t)(((limit >> 16) & 0x0F) | (flags & 0xF0));
    table[index].base_high   = (uint8_t)((base >> 24) & 0xFF);
}

static inline cpu_gdt_t *current_gdt(void)
{
    if (smp_cpu_count() <= 1)
        return &bsp_gdt;
    uint32_t id = lapic_id();
    cpu_gdt_t *c = id < ACPI_MAX_CPUS ? cpu_gdts[id] : NULL;
    return c ? c : &bsp_gdt;
}

static void gdt_load_cpu(cpu_gdt_t *c)
{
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
                     : "m"(c->gdt_ptr), "i"(GDT_KERNEL_DATA), "i"(GDT_KERNEL_CODE)
                     : "eax", "memory");
    __asm__ volatile("ltr %%ax" : : "a"(0x28) : "memory");
}

void gdt_init(void)
{
    memset(&bsp_gdt, 0, sizeof(bsp_gdt));
    memset(cpu_gdts, 0, sizeof(cpu_gdts));

    gdt_set_entry(bsp_gdt.gdt, 0, 0, 0, 0, 0);
    gdt_set_entry(bsp_gdt.gdt, 1, 0, 0x000FFFFF, 0x9A, 0xC0);
    gdt_set_entry(bsp_gdt.gdt, 2, 0, 0x000FFFFF, 0x92, 0xC0);
    gdt_set_entry(bsp_gdt.gdt, 3, 0, 0x000FFFFF, 0xFA, 0xC0);
    gdt_set_entry(bsp_gdt.gdt, 4, 0, 0x000FFFFF, 0xF2, 0xC0);
    bsp_gdt.tss.ss0 = GDT_KERNEL_DATA;
    bsp_gdt.tss.trap_iomap = sizeof(bsp_gdt.tss) << 16;
    gdt_set_entry(bsp_gdt.gdt, 5, (uint32_t)(uintptr_t)&bsp_gdt.tss,
                  sizeof(bsp_gdt.tss) - 1, 0x89, 0);
    gdt_set_entry(bsp_gdt.gdt, 6, 0, 0x000FFFFF, 0xF2, 0xC0);
    gdt_set_entry(bsp_gdt.gdt, GDT_USER_FS >> 3, 0, 0x000FFFFF, 0xF2, 0xC0);

    bsp_gdt.gdt_ptr.limit = (uint16_t)(sizeof(bsp_gdt.gdt) - 1);
    bsp_gdt.gdt_ptr.base  = (uint32_t)(uintptr_t)&bsp_gdt.gdt;
    cpu_gdts[0] = &bsp_gdt;

    gdt_load_cpu(&bsp_gdt);
}

void gdt_bind_bsp(uint32_t apic_id)
{
    if (apic_id < ACPI_MAX_CPUS)
        cpu_gdts[apic_id] = &bsp_gdt;
}

bool gdt_init_ap(uint32_t apic_id)
{
    if (apic_id >= ACPI_MAX_CPUS)
        return false;
    if (cpu_gdts[apic_id])
        return true;
    cpu_gdt_t *c = kcalloc(1, sizeof(*c));
    if (!c)
        return false;
    memcpy(c->gdt, bsp_gdt.gdt, sizeof(c->gdt));
    c->tss.ss0 = GDT_KERNEL_DATA;
    c->tss.trap_iomap = sizeof(c->tss) << 16;
    gdt_set_entry(c->gdt, 5, (uint32_t)(uintptr_t)&c->tss,
                  sizeof(c->tss) - 1, 0x89, 0);
    c->gdt_ptr.limit = (uint16_t)(sizeof(c->gdt) - 1);
    c->gdt_ptr.base  = (uint32_t)(uintptr_t)&c->gdt;
    cpu_gdts[apic_id] = c;
    return true;
}

void gdt_load_ap(uint32_t apic_id)
{
    cpu_gdt_t *c = apic_id < ACPI_MAX_CPUS ? cpu_gdts[apic_id] : NULL;
    if (c)
        gdt_load_cpu(c);
}

void gdt_set_kernel_stack(uintptr_t top)
{
    current_gdt()->tss.esp0 = (uint32_t)top;
}

void gdt_set_user_tls(uintptr_t top)
{
    gdt_set_entry(current_gdt()->gdt, 6, (uint32_t)top, 0x000FFFFF, 0xF2, 0xC0);
}

void gdt_set_user_fs(uintptr_t base)
{
    gdt_set_entry(current_gdt()->gdt, GDT_USER_FS >> 3, base, 0x000FFFFF, 0xF2, 0xC0);
}

/* APM 1.2 requires consecutive CPL0 descriptors, with byte limits. */
void gdt_apm(const boot_apm_t *bios)
{
    if (!bios) {
        memset(bsp_gdt.gdt + 7, 0, 3 * sizeof(*bsp_gdt.gdt));
        return;
    }
    gdt_set_entry(bsp_gdt.gdt, 7, bios->code32 << 4, bios->length32 - 1, 0x9a, 0x40);
    gdt_set_entry(bsp_gdt.gdt, 8, bios->code16 << 4, bios->length16 - 1, 0x9a, 0);
    gdt_set_entry(bsp_gdt.gdt, 9, bios->data << 4, bios->data_length - 1, 0x92, 0x40);
}

/* The flat model is identical for every core during trampoline bring-up;
 * once an AP enters ap_entry() it switches to its own GDT and TSS. */
const void *gdt_pointer(void)
{
    return &bsp_gdt.gdt_ptr;
}
