/* 8253/8254 programmable interval timer, used as the system tick.
 *
 * The tick rate is 1 kHz so timer_ticks() is simply milliseconds of uptime,
 * which the taskbar clock, the cursor blink and timer_sleep() all build on.
 */

#include <arch/platform.h>
#include <arch/io.h>
#include <arch/lapic.h>

#define PIT_CHANNEL0   0x40
#define PIT_COMMAND    0x43
#define PIT_BASE_HZ    1193182u
#define ACTIVE_TICK_MS 4u

static volatile uint64_t ticks;
static volatile uint32_t timer_irqs;
static uint32_t          tick_hz = TIMER_HZ;
static uint32_t          active_ms = 1;
static volatile uint32_t last_step = 1;
static volatile uint32_t idle_ms;
static uint32_t fraction;
static unsigned local_period;
static volatile unsigned probes;
static uint32_t cycles_per_ms, cycle_base;

static void program(uint8_t mode, uint16_t count)
{
    outb(PIT_COMMAND, mode);
    outb(PIT_CHANNEL0, count);
    outb(PIT_CHANNEL0, count >> 8);
}

static void timer_isr(regs_t *regs)
{
    UNUSED(regs);
    uint32_t step = idle_ms ? idle_ms : active_ms;
    last_step = step;
    ticks += step;
    idle_ms = 0;
    timer_irqs++;
}

uint32_t timer_interrupts(void) { return timer_irqs; }
uint32_t timer_tick_step(void) { return last_step; }
unsigned timer_lapic_period(void) { return local_period; }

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

bool timer_lapic_interrupt(regs_t *regs)
{
    if (!local_period) {
        probes++;
        return false;
    }
    /* Virtual LAPIC periodic expirations coalesce while a host renderer
     * blocks the vCPU. Recover whole lost intervals, not extra preemptions. */
    uint32_t now = arch_cycle_sample();
    uint32_t step_cycles = cycles_per_ms * active_ms;
    if (step_cycles && !idle_ms) {
        uint32_t elapsed = now - cycle_base;
        unsigned intervals = (elapsed + step_cycles / 2) / step_cycles;
        if (intervals > 1 && intervals <= 100)
            ticks += (uint64_t)(intervals - 1) * active_ms;
    }
    cycle_base = now;
    timer_isr(regs);
    return true;
}

/* Keep IRQ0 as the reference until the local timer has both counted
 * through HLT and delivered periodic interrupts on the boot CPU. */
void timer_try_lapic(void)
{
    if (!arch_has_lapic() || !arch_lapic_always_running() || tick_hz != TIMER_HZ)
        return;
    lapic_timer_setup();
    timer_sleep(1);
    unsigned first = lapic_timer_remaining();
    uint32_t start = arch_cycle_sample();
    timer_sleep(8);
    unsigned middle = lapic_timer_remaining();
    uint32_t mid = arch_cycle_sample();
    timer_sleep(8);
    unsigned last = lapic_timer_remaining();
    uint32_t end = arch_cycle_sample();
    unsigned a = (first - middle) / 8, b = (middle - last) / 8;
    if (!last || a < 100 || a > 2000000 || MAX(a, b) - MIN(a, b) > a / 20)
        goto failed;
    unsigned period = (a + b) / 2;
    lapic_timer_set(period, true);
    timer_sleep(8);
    if (probes < 6 || probes > 10)
        goto failed;
    cli();
    irq_uninstall(0);
    program(0x30, 0xffff);
    uint32_t t0 = (mid - start) / 8, t1 = (end - mid) / 8;
    if (t0 && MAX(t0, t1) - MIN(t0, t1) <= t0 / 20)
        cycles_per_ms = (t0 + t1) / 2;
    cycle_base = arch_cycle_sample();
    local_period = period;
    sti();
    klog("[time] LAPIC timer: %u counts/ms, idle one-shot\n", period);
    return;
failed:
    lapic_timer_set(0, false);
    klog("[time] LAPIC calibration rejected, retaining PIT\n");
}

static unsigned remaining(void)
{
    if (local_period)
        return lapic_timer_remaining();
    outb(PIT_COMMAND, 0);
    unsigned low = inb(PIT_CHANNEL0);
    return low | ((unsigned)inb(PIT_CHANNEL0) << 8);
}

unsigned timer_phase_us(void)
{
    bool saved = irq_save();
    unsigned ms_counts = local_period ? local_period : PIT_BASE_HZ / tick_hz;
    unsigned cur_period = ms_counts * (idle_ms ? idle_ms : active_ms);
    unsigned left = remaining();
    irq_restore(saved);
    unsigned elapsed = cur_period - MIN(left, cur_period);
    return (unsigned)(((uint64_t)elapsed * 1000u / ms_counts) % 1000u);
}

uint64_t timer_monotonic_us(void)
{
    static uint64_t last;
    bool saved = irq_save();
    unsigned ms_counts = local_period ? local_period : PIT_BASE_HZ / tick_hz;
    unsigned cur_period = ms_counts * (idle_ms ? idle_ms : active_ms);
    unsigned left = remaining();
    uint64_t elapsed = (uint64_t)fraction + (cur_period - MIN(left, cur_period));
    uint64_t us = ticks * 1000 + elapsed * 1000 / ms_counts;
    /* A periodic reload can precede delivery of its pending IRQ. */
    if (us > last)
        last = us;
    us = last;
    irq_restore(saved);
    return us;
}

void timer_set_coarse(bool enable)
{
    if (tick_hz != TIMER_HZ)
        return;
    uint32_t want = enable ? ACTIVE_TICK_MS : 1u;
    bool saved = irq_save();
    if (active_ms != want) {
        unsigned period = local_period ? local_period : PIT_BASE_HZ / TIMER_HZ;
        unsigned cur_period = period * active_ms;
        unsigned left = remaining();
        if (left <= cur_period)
            fraction += cur_period - left;
        if (fraction >= period) {
            ticks += fraction / period;
            fraction %= period;
        }
        active_ms = want;
        if (local_period) {
            cycle_base = arch_cycle_sample();
            lapic_timer_set(period * active_ms, true);
        } else {
            program(0x34, (uint16_t)(period * active_ms));
        }
    }
    irq_restore(saved);
}

/* BSP scheduler stack only. Run a bounded one-shot while halted;
 * restore the active preemption clock before dispatching any work. */
void timer_idle_until(uint64_t deadline)
{
    cli();
    uint64_t now = ticks;
    if (tick_hz != TIMER_HZ || deadline <= now) {
        arch_idle();
        return;
    }
    unsigned period = local_period ? local_period : PIT_BASE_HZ / TIMER_HZ;
    unsigned cur_period = period * active_ms;
    unsigned active = remaining();
    if (active <= cur_period)
        fraction += cur_period - active;
    if (fraction >= period) {
        unsigned whole = fraction / period;
        ticks += whole;
        fraction %= period;
        now += whole;
    }
    if (deadline <= now) {
        if (local_period) {
            cycle_base = arch_cycle_sample();
            lapic_timer_set(cur_period, true);
        } else {
            program(0x34, (uint16_t)cur_period);
        }
        sti();
        return;
    }
    unsigned max_idle = local_period ? 200u : 50u;
    if (local_period && period) {
        unsigned cap = 0x7fffffffu / period;
        if (max_idle > cap)
            max_idle = cap;
    }
    idle_ms = MIN((uint32_t)(deadline - now), max_idle);
    unsigned count = period * idle_ms - fraction;
    if (!count)
        count = 1;
    if (local_period)
        lapic_timer_set(count, false);
    else
        program(0x30, (uint16_t)count);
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
    if (local_period) {
        cycle_base = arch_cycle_sample();
        lapic_timer_set(cur_period, true);
    } else {
        program(0x34, (uint16_t)cur_period);
    }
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
