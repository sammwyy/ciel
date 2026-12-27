/* Local APIC register access. The LAPIC's MMIO page lives well above 1 MiB
 * (0xFEE00000 on every machine QEMU or real firmware hands us) but that
 * address is covered by the identity map like everything else, so it is
 * used directly as a pointer. */

#include <arch/lapic.h>
#include <ciel/kernel.h>

#define LAPIC_REG_ID     0x020
#define LAPIC_REG_EOI    0x0B0
#define LAPIC_REG_SVR    0x0F0
#define LAPIC_REG_ICR_LO 0x300
#define LAPIC_REG_ICR_HI 0x310
#define LAPIC_LVT_TIMER  0x320
#define LAPIC_INITIAL    0x380
#define LAPIC_CURRENT    0x390
#define LAPIC_DIVIDE     0x3E0

#define LAPIC_SVR_ENABLE (1u << 8)
#define ICR_DELIVERY_PENDING (1u << 12)
#define ICR_INIT     0x00004500u /* delivery=INIT, level assert, edge */
#define ICR_STARTUP  0x00004600u /* delivery=Startup, edge */

static volatile uint32_t *lapic;

static inline uint32_t lapic_read(uint32_t reg)
{
    return lapic[reg / 4];
}

static inline void lapic_write(uint32_t reg, uint32_t value)
{
    lapic[reg / 4] = value;
}

void lapic_init(uint32_t phys_base)
{
    lapic = (volatile uint32_t *)(uintptr_t)phys_base;
    /* Spurious vector 0xFF: any value works since Ciel never expects one,
     * it just has to sit above the 32 CPU exception vectors. */
    lapic_write(LAPIC_REG_SVR, lapic_read(LAPIC_REG_SVR) |
                               LAPIC_SVR_ENABLE | 0xFF);
}

uint32_t lapic_id(void)
{
    return lapic ? lapic_read(LAPIC_REG_ID) >> 24 : 0;
}

void lapic_eoi(void)
{
    if (lapic)
        lapic_write(LAPIC_REG_EOI, 0);
}

void lapic_timer_setup(void)
{
    lapic_write(LAPIC_LVT_TIMER, (1u << 16) | LAPIC_TIMER_VECTOR);
    lapic_write(LAPIC_DIVIDE, 3); /* Divide by 16. */
    lapic_write(LAPIC_INITIAL, UINT32_MAX);
}

void lapic_timer_set(uint32_t count, bool periodic)
{
    uint32_t mode = !count ? 1u << 16 : periodic ? 1u << 17 : 0;
    lapic_write(LAPIC_LVT_TIMER, LAPIC_TIMER_VECTOR | mode);
    lapic_write(LAPIC_INITIAL, count);
}

uint32_t lapic_timer_remaining(void)
{
    return lapic_read(LAPIC_CURRENT);
}

static void icr_wait_idle(void)
{
    while (lapic_read(LAPIC_REG_ICR_LO) & ICR_DELIVERY_PENDING)
        ;
}

void lapic_wake(uint32_t apic_id)
{
    icr_wait_idle();
    lapic_write(LAPIC_REG_ICR_HI, apic_id << 24);
    lapic_write(LAPIC_REG_ICR_LO, LAPIC_WAKE_VECTOR);
}

void lapic_send_init(uint32_t apic_id)
{
    lapic_write(LAPIC_REG_ICR_HI, apic_id << 24);
    lapic_write(LAPIC_REG_ICR_LO, ICR_INIT);
    icr_wait_idle();
}

void lapic_send_sipi(uint32_t apic_id, uint8_t vector)
{
    lapic_write(LAPIC_REG_ICR_HI, apic_id << 24);
    lapic_write(LAPIC_REG_ICR_LO, ICR_STARTUP | vector);
    icr_wait_idle();
}
