/* 8253/8254 programmable interval timer, used as the system tick.
 *
 * The tick rate is 1 kHz so timer_ticks() is simply milliseconds of uptime,
 * which the taskbar clock, the cursor blink and timer_sleep() all build on.
 */

#include <arch/platform.h>
#include <arch/io.h>

#define PIT_CHANNEL0 0x40
#define PIT_COMMAND  0x43
#define PIT_BASE_HZ  1193182u

static volatile uint64_t ticks;
static volatile uint32_t timer_irqs;
static uint32_t          tick_hz = TIMER_HZ;
static volatile uint32_t idle_ms;
static uint32_t fraction;

static void program(uint8_t mode, uint16_t count)
{
    outb(PIT_COMMAND, mode);
    outb(PIT_CHANNEL0, count);
    outb(PIT_CHANNEL0, count >> 8);
}

static void timer_isr(regs_t *regs)
{
    UNUSED(regs);
    ticks += idle_ms ? idle_ms : 1;
    idle_ms = 0;
    timer_irqs++;
}

uint32_t timer_interrupts(void) { return timer_irqs; }

void timer_init(uint32_t frequency)
{
    if (frequency == 0)
        frequency = TIMER_HZ;
    tick_hz = frequency;

    uint32_t divisor = PIT_BASE_HZ / frequency;
    if (divisor == 0)
        divisor = 1;
    if (divisor > 0xFFFF)
        divisor = 0xFFFF;

    /* Mode 2 counts down linearly, also across interrupted idle entries. */
    program(0x34, divisor);

    ticks = 0;
    irq_install(0, timer_isr);
}

static unsigned remaining(void)
{
    outb(PIT_COMMAND, 0);
    unsigned low = inb(PIT_CHANNEL0);
    return low | ((unsigned)inb(PIT_CHANNEL0) << 8);
}

/* BSP scheduler stack only. Run a bounded mode-0 one-shot while halted;
 * put the 1 ms preemption clock back before dispatching any work. */
void timer_idle_until(uint64_t deadline)
{
    cli();
    uint64_t now = ticks;
    if (tick_hz != TIMER_HZ || deadline <= now + 1) {
        arch_idle();
        return;
    }
    unsigned period = PIT_BASE_HZ / TIMER_HZ;
    unsigned active = remaining();
    if (active <= period)
        fraction += period - active;
    if (fraction >= period) {
        ticks++;
        fraction -= period;
        now++;
    }
    idle_ms = MIN(deadline - now, 50u);
    unsigned count = period * idle_ms - fraction;
    program(0x30, count);
    __asm__ volatile("sti; hlt; cli" ::: "memory");
    if (idle_ms) {
        /* An input IRQ beat IRQ0. Latch before reading the two bytes. */
        unsigned left = remaining();
        if (left <= count)
            fraction += count - left;
        ticks += fraction / period;
        fraction %= period;
        idle_ms = 0;
    } else {
        fraction = 0;
    }
    program(0x34, period);
    sti();
}

uint64_t timer_ticks(void)
{
    /* 64-bit read on a 32-bit machine: retry if the low half wrapped. */
    uint64_t value;
    do {
        value = ticks;
    } while (value != ticks);
    return value;
}

uint32_t timer_seconds(void)
{
    return (uint32_t)(timer_ticks() / tick_hz);
}

void timer_sleep(uint32_t ms)
{
    uint64_t target = timer_ticks() + ms;
    while (timer_ticks() < target)
        arch_idle();
}
