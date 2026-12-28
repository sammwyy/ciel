/* Lifetime and frame pacing of the graphical session. */
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/mm/memory.h>
#include <ciel/preferences.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>

static uint64_t next_frame, next_tick;
static unsigned phase;
static bool pending_paint, pending_move;

/* 16/17/17 ms at 60 Hz. Anchor to the deadline, not the (possibly
 * late) wakeup, and never replay missed frames in a burst after idle. */
static uint64_t advance(uint64_t deadline, uint64_t now)
{
    if (now >= deadline + FRAME_MS / 2) {
        deadline = now;
        phase = 0;
    }
    phase += 1000;
    deadline += phase / 60;
    phase %= 60;
    return deadline;
}

void desktop_start(void)
{
    preferences_display();
    frame_stats = (ciel_frame_stats_t){.write_combining = gfx_uses_wc()};
    wm_init();
    desktop_user_window_init();
    shell_build_desktop();
    mouse_set_bounds(gfx_width(), gfx_height());
    compositor_present(true, true);
    next_tick = next_frame = timer_ticks();
    phase = 0;
    pending_paint = pending_move = false;
}

uint64_t desktop_next_wakeup(void)
{
    if (pending_paint || pending_move || wm_pointer_captured())
        return 0;
    return desktop_client_deadline(next_tick);
}

bool desktop_step(void *context)
{
    UNUSED(context);
    bool moved;
    bool dirty = shell_poll_desktop(&moved);
    if (shell_logout_requested()) {
        wm_drag_cancel();
        icon_cache_clear();
        return true;
    }

    /* Polling consumes input and damage flags even on a skipped frame. */
    pending_paint |= dirty;
    pending_move |= moved;
    uint64_t now = timer_ticks();
    preferences_poll(now);
    if (now < next_frame)
        return false;
    if (pending_move && wm_pointer_captured()) {
        wm_flush_drag();
        pending_paint |= wm_any_dirty();
        frame_stats.compose_ms += (uint32_t)(timer_ticks() - now);
    }
    bool full = wm_take_full_redraw();
    bool present = pending_paint || pending_move || full;
    /* A tick requests work for the next frame. Idle ticks do not throttle
     * the first input after an idle period or trigger framebuffer writes. */
    if (present || now >= next_tick) {
        if (pmm_free_bytes() < 512 * 1024)
            icon_cache_clear();
        next_tick = advance(present ? next_frame : next_tick, now);
        desktop_frame_tick(now);
    }
    if (present) {
        next_frame = next_tick;
        compositor_present(pending_paint, full);
        pending_paint = pending_move = false;
    }
    return false;
}

/* Shutdown */

NORETURN void desktop_shutdown(bool reboot)
{
    bool failed = session_sync() != FS_OK;
    const char *message = failed ? "Disk sync failed. Check the volume before reuse." :
                          reboot ? "Restarting Ciel..."
                                 : "It is safe to turn off your computer.";
    gfx_clip_reset();
    gfx_clear(RGB(0x14, 0x35, 0x7c));
    widget_icon_name(gfx_width() / 2 - 24, gfx_height() / 2 - 90, 48,
                     "ciel_white");
    gfx_text(gfx_width() / 2 - gfx_text_width(message) / 2, gfx_height() / 2,
             message, RGB(0xf2, 0xf6, 0xff));
    gfx_mark_all_dirty();
    gfx_present();

    klog("[power] %s\n", failed ? message : reboot ? "Restart" : "Shutdown");
    if (failed)
        arch_halt();
    timer_sleep(900);

    if (reboot)
        arch_reboot();
    arch_shutdown();
}
