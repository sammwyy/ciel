#include "internal.h"
#include <ciel/user_window.h>

bool shell_handle_global_key(const key_event_t *ev)
{
    if (shell_lock_key(ev))
        return true;
    shell_tooltip_hide();
    if (ev->code == KEY_ESCAPE && wm_drag_escape())
        return true;
    wm_drag_cancel();

    if (shell_disk_key(ev) || shell_power_key(ev) || shell_guide_key(ev) ||
        shell_props_key(ev) || shell_switcher_key(ev) || shell_notify_panel_key(ev) ||
        shell_popup_key(ev) || shell_menu_key(ev) ||
        shell_handle_shortcut(ev))
        return true;
    if ((ev->mods & KMOD_CTRL) && ev->code == KEY_ESCAPE) {
        shell_menu_toggle();
        return true;
    }
    if (ev->code == KEY_SUPER) {
        shell_menu_toggle();
        return true;
    }
    if (ev->code == KEY_F12) {
        shell_menu_toggle();
        return true;
    }
    if ((ev->mods & KMOD_ALT) && ev->code == KEY_F4) {
        window_t *focused = wm_focused();
        if (focused)
            wm_request_close(focused);
        shell_damage.taskbar = true;
        return true;
    }
    return shell_desktop_icon_key(ev);
}

void shell_handle_mouse_event(const mouse_event_t *ev)
{
    if (shell_lock_mouse(ev))
        return;
    if (shell_disk_mouse(ev)) {
        wm_drag_cancel();
        return;
    }
    if (wm_drag_mouse(ev))
        return;
    if (wm_pointer_captured()) {
        wm_handle_mouse(ev);
        return;
    }
    if (shell_power_mouse(ev) || shell_guide_mouse(ev) || shell_props_mouse(ev) ||
        shell_switcher_mouse(ev) || shell_notify_panel_mouse(ev))
        return;
    if (ev->moved) {
        shell_taskbar_autohide_update(ev->x, ev->y);
        shell_track_hover(ev->x, ev->y);
    }
    if (ev->pressed)
        shell_tooltip_hide();

    if (shell_handle_popup_mouse(ev) || shell_menu_mouse(ev)) {
        desktop_pointer_target(NULL, 0, 0, ev->pressed != 0);
        return;
    }

    if (!shell_taskbar_hidden() && rect_contains(shell_taskbar_rect(), ev->x, ev->y)) {
        desktop_pointer_target(NULL, 0, 0, ev->pressed != 0);
        shell_handle_taskbar_click(ev);
        return;
    }

    if (!wm_handle_mouse(ev))
        shell_handle_desktop_click(ev);
    else if (ev->pressed)
        shell_desktop_select(-1);
}
