/* Local APIC: per-CPU interrupt controller, and the only way to send the
 * INIT/SIPI IPIs that start an SMP application processor. */
#ifndef CIEL_LAPIC_H
#define CIEL_LAPIC_H

#include <ciel/types.h>

/* Software-enables the calling core's local APIC. Every core (the boot
 * processor included) must call this on itself - it is not shared state. */
void lapic_init(uint32_t phys_base);

uint32_t lapic_id(void);
void     lapic_eoi(void);
#define LAPIC_WAKE_VECTOR 240
#define LAPIC_TIMER_VECTOR 241
void lapic_timer_setup(void);
void lapic_timer_set(uint32_t count, bool periodic);
uint32_t lapic_timer_remaining(void);
void lapic_wake(uint32_t apic_id);

/* IPI helpers used only by SMP bring-up (see kernel/arch/x86/smp.c). */
void lapic_send_init(uint32_t apic_id);
void lapic_send_sipi(uint32_t apic_id, uint8_t vector);

#endif /* CIEL_LAPIC_H */
