#include <arch/platform.h>
#include <ciel/core/async.h>
#include <ciel/audio/audio.h>
#include <ciel/core/bus.h>
#include <ciel/fs/block.h>
#include <ciel/gfx/graphics.h>
#include <ciel/proc/dynlink.h>
#include <ciel/mm/memory.h>
#include <ciel/fs/vfs.h>
#include <ciel/proc/process.h>
#include <ciel/sched/runloop.h>
#include <ciel/sched/thread.h>
#include <ciel/sched/timer.h>
#include <ciel/device/usb.h>

bool kernel_loop_step(kernel_ui_tick_t ui_tick, void *context)
{
    gfx_poll();
    audio_poll();
    process_audio_wake();
    /* Keep deferred work bounded so input and drawing get a turn. */
    bus_dispatch(16);
    async_run(8);
    thread_run(8);
    usb_poll();
    process_schedule();
    fs_io_poll();
    fs_reclaim();
    if (pmm_free_bytes() < 512 * 1024) {
        dynlink_reclaim();
        process_reclaim_text();
    }
    if (pmm_free_bytes() < 128 * 1024)
        block_reclaim();
    ktimer_poll(4);
    return ui_tick && ui_tick(context);
}

static volatile bool loop_halted;
static volatile uint32_t idle_ticks;

void kernel_loop_account_tick(void)
{
    if (loop_halted)
        idle_ticks++;
}

uint32_t kernel_loop_idle_ticks(void)
{
    return idle_ticks;
}

void kernel_loop_run(kernel_ui_tick_t ui_tick, void *context)
{
    for (;;) {
        if (kernel_loop_step(ui_tick, context))
            return;
        loop_halted = true;
        arch_idle();
        loop_halted = false;
    }
}
