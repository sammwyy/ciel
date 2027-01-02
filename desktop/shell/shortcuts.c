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

    if (ev->code == KEY_PRINTSCREEN) {
        shell_screenshot((ev->mods & KMOD_ALT) != 0);
        return true;
    }
    if (ev->code == KEY_VOL_MUTE && audio_available()) {
        audio_set_muted(!audio_is_muted());
        preferences_audio_changed();
        shell_volume_tooltip();
        shell_damage.taskbar = true;
        return true;
    }
    if ((ev->code == KEY_VOL_UP || ev->code == KEY_VOL_DOWN) && audio_available()) {
        int delta = ev->code == KEY_VOL_UP ? 5 : -5;
        int vol = CLAMP((int)audio_get_volume() + delta, 0, 100);
        audio_set_volume((uint8_t)vol);
        if (audio_is_muted() && delta > 0)
            audio_set_muted(false);
        preferences_audio_changed();
        shell_volume_tooltip();
        shell_damage.taskbar = true;
        return true;
    }
    if (super && (ev->mods & KMOD_SHIFT) && key == 's') {
        shell_screenshot(false);
        return true;
    }
    if (super && key == 'l') {
        shell_lock_screen();
        return true;
    }
    if (super && key == 'n') {
        shell_notify_history_toggle();
        return true;
    }
    if (super && (key == '?' || key == '/' || ev->code == KEY_F1)) {
        shell_guide_toggle();
        return true;
    }
    if (super && key == 'v') {
        shell_open_clipboard_menu();
        return true;
    }
    if (super && (key == 'r' || key == 'f' || key == ' ')) {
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
    if (super && (ev->mods & KMOD_CTRL) &&
        (ev->code == KEY_LEFT || ev->code == KEY_RIGHT)) {
        unsigned cur = wm_workspace_index();
        unsigned next = (cur + (ev->code == KEY_RIGHT ? 1u : WM_WORKSPACES - 1u)) % WM_WORKSPACES;
        if (ev->mods & KMOD_SHIFT) {
            window_t *w = wm_focused();
            if (w && w->type != CIEL_WIN_POPUP)
                wm_window_move_workspace(w, next);
        }
        wm_workspace_switch(next);
        shell_damage.taskbar = true;
        return true;
    }
    if (super && (ev->mods & KMOD_CTRL) && ev->ch >= '1' && ev->ch < '1' + WM_WORKSPACES) {
        unsigned idx = (unsigned)(ev->ch - '1');
        if (ev->mods & KMOD_SHIFT) {
            window_t *w = wm_focused();
            if (w && w->type != CIEL_WIN_POPUP)
                wm_window_move_workspace(w, idx);
        }
        wm_workspace_switch(idx);
        shell_damage.taskbar = true;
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
