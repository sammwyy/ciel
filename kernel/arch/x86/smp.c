/* SMP application-processor bring-up - see ciel/smp.h for the scope of
 * what this does (and deliberately does not yet do). */

#include <arch/acpi.h>
#include <arch/platform.h>
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include <arch/lapic.h>
#include <ciel/mm/memory.h>
#include <ciel/proc/process.h>
#include <ciel/sched/smp.h>
#include <ciel/lib/string.h>
#include <ciel/sched/thread.h>
#include <ciel/sched/timer.h>

#define AP_STACK_SIZE (16u * 1024u)

extern uint8_t ap_trampoline_start[];
extern uint8_t ap_trampoline_end[];
extern uint8_t ap_gdt_ptr_copy[6]; /* 6-byte GDTR image, inside the blob */

/* Both read by trampoline.S, in 32-bit protected mode, right before it
 * calls ap_entry(). APs are brought up one at a time (see the loop below),
 * so there is never more than one core reading ap_stack_top at once. */
uint32_t ap_stack_top;

static volatile uint32_t cpus_online = 1; /* the boot processor counts itself */
static uint32_t lapic_phys_base;
static uint32_t bsp_apic_id;
static uint8_t  online_apic_ids[ACPI_MAX_CPUS];

uint32_t smp_bsp_apic_id(void)
{
    return bsp_apic_id;
}

uint32_t smp_cpu_count(void)
{
    return cpus_online;
}

uint32_t smp_cpu_apic_id(size_t index)
{
    return index < cpus_online && index < ACPI_MAX_CPUS ? online_apic_ids[index] : bsp_apic_id;
}

uint32_t smp_cpu_index(void)
{
    if (cpus_online <= 1)
        return 0;
    uint32_t id = lapic_id();
    return id < ACPI_MAX_CPUS ? id : 0;
}

/* Entered by trampoline.S once an AP has reached 32-bit protected mode
 * with paging still off and only the shared GDT loaded. Never returns. */
void ap_entry(void)
{
    if (!arch_cpu_init(false))
        arch_halt();
    paging_activate();
    idt_load_shared();
    lapic_init(lapic_phys_base);

    uint32_t id = lapic_id();
    gdt_load_ap(id);
    lapic_timer_setup();

    uint32_t slot = __atomic_fetch_add(&cpus_online, 1, __ATOMIC_SEQ_CST);
    if (slot < ACPI_MAX_CPUS)
        online_apic_ids[slot] = (uint8_t)id;
    klog("[smp ] cpu apic=%u up (%u online)\n", id, cpus_online);

    /* Run unpinned kernel workers first, then Ring-3 user processes in
     * parallel with the BSP and other APs; sleep in HLT when idle. */
    for (;;) {
        if (thread_run(4) > 0)
            continue;
        if (process_schedule_ap() > 0)
            continue;
        thread_idle_ap();
    }
}

size_t smp_init(const boot_info_t *info)
{
    if (!arch_has_lapic()) {
        klog("[smp ] no local APIC, using single CPU and PIC\n");
        return 1;
    }
    acpi_madt_info_t madt;
    bool has_madt = acpi_find_madt(info, &madt);

    /* Bring up this core's own local APIC either way: even single-core,
     * thread.c needs lapic_id() to answer "which CPU am I". 0xFEE00000 is
     * the architectural default on every machine that has one at all. */
    lapic_phys_base = has_madt ? madt.lapic_address : 0xFEE00000u;
    lapic_init(lapic_phys_base);
    bsp_apic_id = lapic_id();
    online_apic_ids[0] = (uint8_t)bsp_apic_id;
    gdt_bind_bsp(bsp_apic_id);
    process_cpu_init_bsp(bsp_apic_id);

    if (!has_madt) {
        klog("[smp ] no MADT, single-core (apic=%u)\n", bsp_apic_id);
        return cpus_online;
    }
    if (madt.cpu_count <= 1) {
        klog("[smp ] MADT: 1 CPU (apic=%u)\n", bsp_apic_id);
        return cpus_online;
    }

    uint32_t bsp_id = bsp_apic_id;
    memcpy(ap_gdt_ptr_copy, gdt_pointer(), sizeof(ap_gdt_ptr_copy));
    uint8_t vector = (uint8_t)((uintptr_t)ap_trampoline_start >> 12);

    klog("[smp ] MADT: %u CPUs (bsp apic=%u)\n",
        (uint32_t)madt.cpu_count, bsp_id);

    for (size_t i = 0; i < madt.cpu_count; i++) {
        uint32_t id = madt.apic_ids[i];
        if (id == bsp_id || id >= ACPI_MAX_CPUS || bsp_id >= ACPI_MAX_CPUS)
            continue;

        if (!gdt_init_ap(id) || !process_cpu_init_ap(id)) {
            klog("[smp ] OOM preparing per-CPU state for apic=%u\n", id);
            break;
        }
        uint8_t *stack = (uint8_t *)kmalloc(AP_STACK_SIZE);
        if (!stack) {
            klog("[smp ] OOM bringing up apic=%u\n", id);
            break;
        }
        ap_stack_top =
            (uint32_t)(uintptr_t)(stack + AP_STACK_SIZE) & ~0xFu;

        uint32_t before = cpus_online;

        /* Universal MP-startup sequence (Intel MP spec / SDM Vol 3 8.4.4):
         * INIT, wait, SIPI, short wait, SIPI again. Real hardware only
         * needs the first SIPI; sending a second is the documented,
         * harmless way to cover chipsets that drop the first one. */
        lapic_send_init(id);
        timer_sleep(10);
        lapic_send_sipi(id, vector);
        timer_sleep(1);
        lapic_send_sipi(id, vector);

        uint64_t deadline = timer_ticks() + 200;
        while (cpus_online == before && timer_ticks() < deadline)
            __asm__ volatile("pause");

        if (cpus_online == before)
            klog("[smp ] apic=%u did not respond\n", id);
    }

    return cpus_online;
}
