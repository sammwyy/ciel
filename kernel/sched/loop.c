#include <arch/platform.h>
#include <arch/apm.h>
#include <arch/io.h>
#include <ciel/core/async.h>
#include <ciel/audio/audio.h>
#include <ciel/core/bus.h>
#include <ciel/desktop.h>
#include <ciel/window_manager.h>
#include <ciel/fs/block.h>
#include <ciel/gfx/graphics.h>
#include <ciel/proc/dynlink.h>
#include <ciel/mm/memory.h>
#include <ciel/fs/vfs.h>
#include <ciel/proc/process.h>
#include <ciel/sched/kernel_lock.h>
#include <ciel/sched/runloop.h>
#include <ciel/sched/thread.h>
#include <ciel/sched/timer.h>
#include <ciel/device/usb.h>
#include <ciel/device/battery.h>
#include <ciel/device/aml.h>

bool kernel_loop_step(kernel_ui_tick_t ui_tick, void *context)
{
    static uint64_t last_tick_poll;
    static uint64_t last_slow_poll;
    kernel_lock_acquire();
    uint64_t now = timer_ticks();

    gfx_poll();
    audio_poll();
    process_audio_wake();
    /* Keep deferred work bounded so input and drawing get a turn. */
    bus_dispatch(16);
    async_run(8);
    thread_run(8);
    block_poll(now);
    process_schedule();
    fs_io_poll();

    if (now != last_tick_poll) {
        last_tick_poll = now;
        usb_poll();
        fs_reclaim();
        if (pmm_free_bytes() < 768 * 1024) {
            preview_reclaim();
            wm_reclaim_cache(768 * 1024);
        }
        if (pmm_free_bytes() < 512 * 1024) {
            dynlink_reclaim();
            process_reclaim_text();
        }
        bool pressure = pmm_free_bytes() < 128 * 1024;
        block_writeback(fs_clock_ms(), pressure);
        if (pressure)
            block_reclaim();
        ktimer_poll(4);
    }
    if (now >= last_slow_poll + 8) {
        last_slow_poll = now;
        battery_poll(now);
        panel_poll(now);
#ifndef CIEL_NO_MODULES
        apm_poll(now);
#endif
    }
    bool done = ui_tick && ui_tick(context);
    kernel_lock_release();
    return done;
}

static uint32_t idle_ticks;

static uint64_t idle_deadline(uint64_t now, kernel_ui_tick_t tick)
{
    uint64_t next = now + (usb_needs_poll() ? 4 : 200);
    if (fs_io_pending() || async_active() || gfx_uploading())
        next = MIN(next, now + 1);
    /* Keep the short bound only for HID endpoints without an IRQ, and
     * pace cyclic audio DMA polling (~8 ms << 21 ms period) instead of
     * hammering 1000 Hz timer IRQs while audio plays. */
    if (audio_needs_poll())
        next = MIN(next, now + 8);
    uint64_t due = process_next_wakeup();
    next = MIN(next, due);
    due = thread_next_wakeup();
    next = MIN(next, due);
    due = ktimer_next_deadline();
    next = MIN(next, due);
    if (tick == desktop_step) {
        due = desktop_next_wakeup();
        next = MIN(next, due);
    }
    return next;
}

uint32_t kernel_loop_idle_ticks(void)
{
    return idle_ticks;
}

void kernel_loop_run(kernel_ui_tick_t ui_tick, void *context)
{
    timer_set_coarse(true);
    for (;;) {
        uint32_t observed = device_interrupts();
        if (kernel_loop_step(ui_tick, context))
            return;
        kernel_lock_acquire();
        if (!gfx_uploading() && !audio_needs_poll() && !fs_io_pending() &&
            (ui_tick != desktop_step || desktop_next_wakeup() > timer_ticks() + 4))
            process_prefetch_text();
        uint64_t now = timer_ticks();
        uint64_t deadline = idle_deadline(now, ui_tick);
        kernel_lock_release();
        if (deadline <= now)
            continue;
        /* Don't sleep over input or a DMA completion that arrived after
         * polling. Later interrupts stay pending until the atomic STI;HLT. */
        cli();
        if (device_interrupts() != observed) {
            sti();
            continue;
        }
        timer_idle_until(deadline);
        idle_ticks += (uint32_t)(timer_ticks() - now);
    }
}
