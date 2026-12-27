#include "internal.h"
#include <ciel/audio/audio.h>
#include <ciel/user_window.h>

/* Input handling */

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

/* System shortcuts that work no matter which window has focus. */
bool shell_handle_shortcut(const key_event_t *ev)
{
    bool super = ev->mods & KMOD_SUPER;
    bool ctrl_alt = (ev->mods & (KMOD_CTRL | KMOD_ALT)) ==
                    (KMOD_CTRL | KMOD_ALT);
    int key = lower(ev->code);

    if (super && (key == 'r' || key == 'f')) {
        shell_popup_close();
        shell_launch_tool(key == 'f' ? "find" : "run");
        return true;
    }
    if ((ev->mods & KMOD_CTRL) && (ev->mods & KMOD_SHIFT) &&
        ev->code == KEY_ESCAPE) {
        shell_launch_id(APP_TASKMGR);
        return true;
    }
    if ((super || ctrl_alt) && key == 'd') {
        shell_popup_close();
        wm_show_desktop();
        shell_damage.taskbar = true;
        return true;
    }
    if ((super && key == 'e') || (ctrl_alt && key == 'f')) {
        shell_launch_role("file_manager");
        return true;
    }
    if ((super && key == 't') || (ctrl_alt && key == 't')) {
        shell_launch_role("terminal");
        return true;
    }
    if (super && key == 'i') {
        shell_launch_id(APP_SETTINGS);
        return true;
    }
    if (super && (ev->code == KEY_LEFT || ev->code == KEY_RIGHT)) {
        wm_snap(wm_focused(), ev->code == KEY_LEFT ? -1 : 1);
        return true;
    }
    if (super && ev->code == KEY_UP) {
        wm_maximize(wm_focused());
        return true;
    }
    if (super && ev->code == KEY_DOWN) {
        window_t *w = wm_focused();
        if (w && w->maximized)
            wm_toggle_maximize(w);
        else if (w)
            wm_toggle_minimize(w);
        shell_damage.taskbar = true;
        return true;
    }
    return false;
}
