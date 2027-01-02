/* Big Kernel Lock (BKL) for SMP Ring-3 parallelism.
 *
 * Ring-3 user code executes in parallel across all online CPUs with no lock
 * held. Entering Ring-0 kernel subsystems (syscalls, page faults, scheduler
 * dispatch, BSP main loop) acquires this re-entrant lock so legacy VFS,
 * drivers, IPC, and process tables stay serialized until fine-grained locks
 * replace individual paths.
 *
 * On single-core machines (smp_cpu_count() <= 1) every entry point returns
 * immediately with zero lock contention or MMIO overhead.
 *
 * Deadlock-freedom invariant: hardware IRQs never spin on this lock (timer
 * preemption uses kernel_lock_trylock() only). While the BSP waits for an AP
 * to release the lock, it enables interrupts between CAS retries so timer
 * ticks and device DMA interrupts continue advancing.
 */

#include <arch/io.h>
#include <arch/lapic.h>
#include <ciel/sched/kernel_lock.h>
#include <ciel/sched/smp.h>

static volatile uint32_t bkl_owner;
static volatile uint32_t bkl_depth;

static inline uint32_t bkl_me(void)
{
    return lapic_id() + 1u;
}

void kernel_lock_acquire(void)
{
    if (smp_cpu_count() <= 1)
        return;
    uint32_t me = bkl_me();
    if (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) == me) {
        bkl_depth++;
        return;
    }
    bool is_bsp = (me - 1u) == smp_bsp_apic_id();
    uint32_t expected = 0;
    if (__atomic_compare_exchange_n(&bkl_owner, &expected, me, false,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        bkl_depth = 1;
        return;
    }
    bool saved_if = irq_save();
    for (;;) {
        if (is_bsp) {
            sti();
            while (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) != 0)
                __asm__ volatile("pause");
            cli();
        } else {
            while (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) != 0)
                __asm__ volatile("pause");
        }
        expected = 0;
        if (__atomic_compare_exchange_n(&bkl_owner, &expected, me, false,
                                        __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            bkl_depth = 1;
            irq_restore(saved_if);
            return;
        }
    }
}

bool kernel_lock_trylock(void)
{
    if (smp_cpu_count() <= 1)
        return true;
    uint32_t me = bkl_me();
    if (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) == me) {
        bkl_depth++;
        return true;
    }
    uint32_t expected = 0;
    if (__atomic_compare_exchange_n(&bkl_owner, &expected, me, false,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        bkl_depth = 1;
        return true;
    }
    return false;
}

void kernel_lock_release(void)
{
    if (smp_cpu_count() <= 1)
        return;
    uint32_t me = bkl_me();
    if (__atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) != me)
        return;
    if (bkl_depth > 1) {
        bkl_depth--;
        return;
    }
    bkl_depth = 0;
    __atomic_store_n(&bkl_owner, 0u, __ATOMIC_RELEASE);
}

bool kernel_lock_held(void)
{
    if (smp_cpu_count() <= 1)
        return true;
    return __atomic_load_n(&bkl_owner, __ATOMIC_RELAXED) == bkl_me();
}
