/* Lifetime and frame pacing of the graphical session. */
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/device/battery.h>
#include <ciel/mm/memory.h>
#include <ciel/preferences.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>

static uint64_t next_frame, next_tick;
static unsigned phase;
static bool pending_paint, pending_move;

/* Pace both compositing and client frame requests. Never replay missed
 * frames in a burst after idle. Audio and input keep their own deadlines. */
static uint64_t advance(uint64_t deadline, uint64_t now)
{
    unsigned plan = preferences_power();
    unsigned hz = plan == CIEL_POWER_SAVER ? 30 :
                  plan == CIEL_POWER_BALANCED &&
                  (battery_status()->flags & CIEL_BATTERY_DISCHARGING) ? 45 : 60;
    if (now >= deadline + 500 / hz) {
        deadline = now;
        phase = 0;
    }
    phase += 1000;
    deadline += phase / hz;
    phase %= hz;
    return deadline;
}

void desktop_start(void)
{
    preferences_display();
    desktop_idle_reset();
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
    uint64_t idle = desktop_idle_deadline();
    if (idle) {
        uint64_t timer = desktop_client_deadline(~(uint64_t)0);
        return MIN(idle, timer);
    }
    if (pending_paint || pending_move || wm_pointer_captured())
        return next_frame;
    return desktop_client_deadline(next_tick);
}

void desktop_present_now(void)
{
    next_frame = 0;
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
    if (desktop_idle_frame(now))
        return false;
    if (!wm_pointer_captured() && gfx_poll_window(now)) {
        mouse_set_bounds(gfx_width(), gfx_height());
        wm_display_changed();
        pending_paint = true;
    }
    if (now < next_frame)
        return false;
    desktop_flush_hover();
    if (pending_move && wm_pointer_captured()) {
        wm_flush_drag();
        pending_paint |= wm_any_dirty();
        frame_stats.compose_ms += (uint32_t)(timer_ticks() - now);
    }
    bool full = wm_take_full_redraw();
    bool present = pending_paint || pending_move || full;
    /* A tick requests work for the next frame. Idle ticks do not throttle
     * the first input after an idle period or trigger framebuffer writes. */
    static uint64_t next_mem_check;
    if (present || now >= next_tick) {
        if (now >= next_mem_check) {
            next_mem_check = now + 500;
            if (pmm_free_bytes() < 512 * 1024)
                icon_cache_clear();
        }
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
    const fb_info_t *fb = gfx_info();
    if (fb && fb->band_h > 0) {
        for (int by = 0; by < fb->height; by += fb->band_h) {
            int bh = MIN(fb->band_h, fb->height - by);
            rect_t band = rect_make(0, by, fb->width, bh);
            gfx_band_begin(by, band);
            gfx_clear(RGB(0x14, 0x35, 0x7c));
            widget_icon_name(gfx_width() / 2 - 24, gfx_height() / 2 - 90, 48,
                             "ciel_white");
            gfx_text(gfx_width() / 2 - gfx_text_width(message) / 2, gfx_height() / 2,
                     message, RGB(0xf2, 0xf6, 0xff));
            gfx_present_band(band);
        }
        gfx_band_end();
    } else {
        gfx_clip_reset();
        gfx_clear(RGB(0x14, 0x35, 0x7c));
        widget_icon_name(gfx_width() / 2 - 24, gfx_height() / 2 - 90, 48,
                         "ciel_white");
        gfx_text(gfx_width() / 2 - gfx_text_width(message) / 2, gfx_height() / 2,
                 message, RGB(0xf2, 0xf6, 0xff));
        gfx_mark_all_dirty();
        gfx_present();
    }

    klog("[power] %s\n", failed ? message : reboot ? "Restart" : "Shutdown");
    if (failed)
        arch_halt();
    timer_sleep(900);

    if (reboot)
        arch_reboot();
    arch_shutdown();
}
