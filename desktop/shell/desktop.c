#include "internal.h"
#include <ciel/device/battery.h>

shell_damage_t shell_damage = { .taskbar = true, .menu = true };

static unsigned battery_warning;
static uint32_t last_clock_second = 0xFFFFFFFF;

/* Overlays */

static bool rects_overlap(rect_t a, rect_t b)
{
    return !rect_empty(rect_intersect(a, b));
}

/* Overlays sit above the windows; anything repainted underneath them has to
 * be covered again. */
void shell_damage_overlays(rect_t area)
{
    if (rects_overlap(shell_taskbar_rect(), area))
        shell_damage.taskbar = true;
    if (shell_menu_visible() && rects_overlap(shell_menu_frame_rect(), area))
        shell_damage.menu = true;
    if (shell_popup_overlaps(area))
        shell_damage.popup = true;
}

bool shell_workspace_clear(void)
{
    return !shell_damage.overlay_visible;
}

static void draw_snap_preview(void)
{
    rect_t r = wm_snap_preview_rect();
    if (rect_empty(r) || r.w < 16 || r.h < 16)
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t box = rect_make(r.x + 6, r.y + 6, r.w - 12, r.h - 12);
    gfx_blend_rect(box.x + 2, box.y + 2, box.w - 4, box.h - 4, COLOR_ACCENT, 48);
    gfx_rect(box.x, box.y, box.w, box.h, COLOR_ACCENT_DARK);
    gfx_rect(box.x + 1, box.y + 1, box.w - 2, box.h - 2, COLOR_ACCENT);
    color_t edge = desktop_dark_mode() ? desktop_colors->gloss : 0xffffff;
    gfx_blend_rect(box.x + 2, box.y + 2, box.w - 4, 1, edge, 95);
    gfx_blend_rect(box.x + 2, box.y + 2, 1, box.h - 4, edge, 70);
}

void shell_draw_overlays(bool full)
{
    shell_damage.overlay_visible = shell_menu_visible() || shell_popup_current() != POPUP_NONE;
    if (full) {
        shell_damage.taskbar = shell_damage.menu = true;
        shell_damage.popup = shell_popup_current() != POPUP_NONE;
    }
    draw_snap_preview();
    if (shell_damage.taskbar)
        shell_draw_taskbar();
    shell_draw_notification();
    if (!shell_menu_visible())
        shell_damage.menu = false;
    else if (shell_damage.menu)
        shell_draw_menu();
    if (shell_damage.popup)
        shell_draw_popup();
    shell_draw_tooltip();
    shell_draw_switcher();
    shell_draw_guide();
    shell_draw_props();
    shell_draw_power();
    shell_draw_disk_prompt();
    shell_draw_lock();
}

bool shell_collect_overlay_rects(rect_t *out, unsigned *count, unsigned max)
{
    if (shell_locked() || shell_switcher_active() ||
        !rect_empty(wm_snap_preview_rect()) || shell_damage.overlay_visible)
        return true;
    if (shell_damage.taskbar && *count < max)
        out[(*count)++] = shell_taskbar_rect();
    if (shell_menu_visible() && shell_damage.menu && *count < max)
        out[(*count)++] = shell_menu_frame_rect();
    if (shell_damage.popup) {
        rect_t pr = shell_popup_rect();
        if (rect_empty(pr))
            return true;
        if (*count < max)
            out[(*count)++] = pr;
    }
    return false;
}

void shell_draw_overlays_band(rect_t band)
{
    shell_damage_t saved = shell_damage;
    shell_damage.overlay_visible = shell_menu_visible() || shell_popup_current() != POPUP_NONE;
    shell_damage.taskbar = !rect_empty(rect_intersect(shell_taskbar_rect(), band));
    shell_damage.menu = shell_menu_visible() && !rect_empty(rect_intersect(shell_menu_frame_rect(), band));
    shell_damage.popup = shell_popup_overlaps(band);
    shell_draw_overlays(false);
    bool ov = shell_damage.overlay_visible;
    shell_damage = saved;
    shell_damage.overlay_visible |= ov;
}

void shell_clear_overlay_damage(void)
{
    shell_damage.taskbar = false;
    shell_damage.menu = false;
    shell_damage.popup = false;
}

static size_t last_window_count;
static window_t *last_focused;

static uint32_t catalog_version;
static unsigned previous_flags;

void shell_preferences_changed(void)
{
    if ((previous_flags ^ preferences_shell()) & CIEL_HIDE_TRAY_APPS)
        shell_tray_reset_apps();
    previous_flags = preferences_shell();
    shell_tooltip_hide();
    shell_popup_close();
    if (shell_menu_visible())
        shell_menu_toggle();
    shell_taskbar_sync_autohide();
    shell_build_desktop_icons();
    wm_invalidate_all();
}

void shell_build_desktop(void)
{
    previous_flags = preferences_shell();
    shell_taskbar_sync_autohide();
    battery_warning = 0;
    last_focused = NULL;
    last_window_count = 0;
    shell_clear_notification();
    shell_tooltip_hide();
    catalog_version = catalog_generation();
    size_t categories = shell_build_menu();
    size_t icons = shell_build_desktop_icons();

    klog("[desk] desktop starting (%dx%d, %u menu categories, %u icons)\n",
         gfx_width(), gfx_height(), (uint32_t)categories,
         (uint32_t)icons);
}

static void check_battery(void)
{
    const ciel_battery_t *b = battery_status();
    uint64_t deadline = battery_shutdown_at(), now = timer_ticks();
    bool low = (b->flags & CIEL_BATTERY_LEVEL) && (b->flags & CIEL_BATTERY_DISCHARGING) &&
               !(b->flags & CIEL_AC_ONLINE) && b->percent <= 15;
    unsigned warning = deadline ? 2 : low;
    if (deadline > now && (warning != battery_warning || !(last_clock_second % 2)))
        desktop_notify("Battery critical. Plug in now! Shutdown in %u s.",
                       (unsigned)(deadline - now + 999) / 1000);
    else if (battery_warning == 2 && !deadline)
        desktop_notify("Battery shutdown cancelled");
    else if (low && !battery_warning)
        desktop_notify("Low battery (%u%%). Connect a charger.", b->percent);
    battery_warning = warning;
}

bool shell_poll_desktop(bool *moved)
{
    bool dirty = false;

    static uint64_t next_catalog_check;
    uint64_t now_ms = timer_ticks();
    if (now_ms >= next_catalog_check) {
        next_catalog_check = now_ms + 250;
        uint32_t gen = catalog_generation();
        if (catalog_version != gen) {
            catalog_version = gen;
            shell_tooltip_hide();
            shell_popup_close();
            shell_build_menu();
            shell_build_desktop_icons();
            wm_invalidate_all();
            dirty = true;
        }
    }

    shell_icons_tick();
    shell_disk_tick();
    /* Keyboard */
    key_event_t key;
    while (keyboard_poll(&key)) {
        if (desktop_idle_input())
            continue;
        if (shell_handle_global_key(&key))
            dirty = true;
        else if (wm_handle_key(&key))
            dirty = true;
    }

    /* Mouse */
    mouse_event_t mouse;
    *moved = false;
    while (mouse_poll(&mouse)) {
        if (desktop_idle_input())
            continue;
        shell_handle_mouse_event(&mouse);
        *moved = true;
    }

    /* Application ticks */
    for (window_t *w = wm_bottom(); w; w = w->above)
        if (w->cls->on_tick && w->cls->on_tick(w)) {
            wm_invalidate(w);
            dirty = true;
        }

    /* Window list changes (apps opening/closing windows on their own)
     * must reach the taskbar buttons. */
    if (wm_count() != last_window_count || wm_focused() != last_focused) {
        last_window_count = wm_count();
        last_focused = wm_focused();
        shell_damage.taskbar = true;
    }

    /* Clock and tray status, once a second. */
    uint32_t second = (uint32_t)(timer_ticks() / 1000);
    if (second != last_clock_second) {
        last_clock_second = second;
        check_battery();
        shell_damage.taskbar = true;
        if (shell_popup_current() == POPUP_TRAY)
            shell_damage.popup = true;
        dirty = true;
    }

    shell_menu_tick();
    dirty |= shell_switcher_tick();
    dirty |= shell_lock_tick();
    dirty |= shell_tooltip_tick();
    dirty |= shell_notification_tick();
    return wm_any_dirty() || shell_damage.taskbar || shell_damage.menu ||
           shell_damage.popup || dirty;
}
