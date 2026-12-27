#include "internal.h"
#include <ciel/fs/storage.h>

static bool active, logout, leaving;
static int selected;

static rect_t dialog(void)
{
    rect_t space = wm_workspace();
    return rect_make((space.w - 420) / 2, (space.h - 154) / 2, 420, 154);
}

static rect_t button(int i)
{
    rect_t r = dialog();
    return rect_make(r.x + r.w - 112 - (i * 104), r.y + 109, 96, 30);
}

void shell_confirm_power(bool sign_out)
{
    active = true;
    logout = sign_out;
    selected = 0;
    shell_clear_notification();
    wm_expose_rect(dialog());
}

bool shell_logout_requested(void)
{
    bool result = leaving;
    if (result)
        active = leaving = false;
    return result;
}

static void choose(int i)
{
    if (!i)
        active = false;
    else if (!logout)
        desktop_shutdown(i == 2);
    else if (storage_sync_all()) {
        active = false;
        desktop_notify("Could not sync storage. Still logged in.");
    } else
        leaving = true;
    wm_expose_rect(dialog());
}

bool shell_power_key(const key_event_t *ev)
{
    if (!active || leaving)
        return active;
    int n = logout ? 2 : 3;
    if (ev->code == KEY_ESCAPE)
        choose(0);
    else if (ev->code == KEY_ENTER || ev->ch == ' ')
        choose(selected);
    else if (ev->code == KEY_LEFT || ev->code == KEY_RIGHT || ev->code == KEY_TAB) {
        selected = (selected + (ev->code == KEY_LEFT || (ev->mods & KMOD_SHIFT) ? 1 : n - 1)) % n;
        wm_expose_rect(dialog());
    }
    return true;
}

bool shell_power_mouse(const mouse_event_t *ev)
{
    if (!active || leaving)
        return active;
    for (int i = 0; i < (logout ? 2 : 3); i++)
        if (rect_contains(button(i), ev->x, ev->y)) {
            if (ev->pressed & MOUSE_LEFT)
                choose(i);
            else if (ev->moved && selected != i) {
                selected = i;
                wm_expose_rect(dialog());
            }
            break;
        }
    return true;
}

void shell_draw_power(void)
{
    if (!active)
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t r = dialog();
    widget_panel(r, COLOR_PANEL, desktop_colors->frame);
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, 24, COLOR_TITLE_ACTIVE, COLOR_ACCENT_DARK);
    const char *label = logout ? "Log Out" : "Shut Down";
    widget_text_centered(rect_make(r.x, r.y, r.w, 26), label, COLOR_ACCENT_TEXT);
    widget_icon_name(r.x + 18, r.y + 44, 40, logout ? "logout" : "power");
    gfx_text(r.x + 74, r.y + 43, logout ? "Log out and return to the login screen?" :
             "Shut down or restart Ciel?", COLOR_TEXT);
    gfx_text(r.x + 74, r.y + 67, "Unsaved changes will be lost.", COLOR_TEXT_DIM);
    gfx_hline(r.x + 12, r.y + 96, r.w - 24, COLOR_BORDER);
    gfx_hline(r.x + 12, r.y + 97, r.w - 24, COLOR_PANEL_LIGHT);
    for (int i = 0; i < (logout ? 2 : 3); i++) {
        rect_t b = button(i);
        shell_draw_glossy_pill(b, COLOR_PANEL_LIGHT, selected == i ? desktop_colors->button : COLOR_PANEL,
                               COLOR_PANEL_LIGHT, selected == i ? COLOR_ACCENT_DARK : COLOR_BORDER);
        widget_text_centered(b, i == 0 ? "Cancel" : i == 1 ? label : "Restart", COLOR_TEXT);
    }
}
