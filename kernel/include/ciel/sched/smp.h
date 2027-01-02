/* SMP application-processor bring-up.
 *
 * smp_init() finds every usable CPU via ACPI's MADT and starts each one
 * (besides the boot processor) through kernel/arch/x86/trampoline.S. Once
 * an AP reports in, it runs unpinned kernel workers cooperatively and
 * sleeps until a scheduler IPI. VFS and desktop work stay on the BSP.
 */
#ifndef CIEL_SMP_H
#define CIEL_SMP_H

#include <ciel/boot_info.h>
#include <ciel/types.h>

/* Returns the number of CPUs now online (always >= 1: the boot processor
 * counts itself even if no other core could be started). */
size_t smp_init(const boot_info_t *info);

/* The boot processor's local APIC ID, valid once smp_init() has run (it
 * always brings up the local APIC, even single-core / without ACPI). Used
 * by kernel/sched/thread.c to keep filesystem/network/gfx-touching threads
 * pinned to the one core whose access to that state is actually safe. */
uint32_t smp_bsp_apic_id(void);
uint32_t smp_cpu_count(void);
uint32_t smp_cpu_apic_id(size_t index);
uint32_t smp_cpu_index(void);

#endif /* CIEL_SMP_H */
