#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/lib/printf.h>

static bool     locked;
static char     password[128];
static unsigned length;
static bool     denied;
static bool     caret = true;
static uint64_t blink_at;

static rect_t card_rect(void)
{
    int w = 380, h = 192;
    return rect_make((gfx_width() - w) / 2, (gfx_height() - h) / 2 - 12, w, h);
}

static rect_t field_rect(void)
{
    rect_t c = card_rect();
    return rect_make(c.x + 24, c.y + 100, c.w - 48, 28);
}

static rect_t button_rect(void)
{
    rect_t c = card_rect();
    return rect_make(c.x + c.w - 118, c.y + c.h - 44, 94, 28);
}

static void clear_secret(void)
{
    volatile char *p = password;
    for (size_t i = 0; i < sizeof(password); i++)
        p[i] = 0;
    length = 0;
}

bool shell_locked(void)
{
    return locked;
}

void shell_lock_screen(void)
{
    if (locked)
        return;
    shell_popup_close();
    if (shell_menu_visible())
        shell_menu_toggle();
    shell_tooltip_hide();
    shell_clear_notification();
    clear_secret();
    denied = false;
    caret = true;
    blink_at = timer_ticks() + 550;
    locked = true;
    wm_invalidate_all();
    klog("[lock] screen locked\n");
}

static void try_unlock(void)
{
    password[length] = '\0';
    bool ok = account_verify_current(password);
    clear_secret();
    if (ok) {
        locked = false;
        denied = false;
        wm_invalidate_all();
        klog("[lock] screen unlocked\n");
    } else {
        denied = true;
        wm_expose_rect(card_rect());
    }
}

bool shell_lock_key(const key_event_t *ev)
{
    if (!locked)
        return false;
    denied = false;
    if (ev->code == KEY_ENTER) {
        try_unlock();
        return true;
    }
    if (ev->code == KEY_ESCAPE) {
        clear_secret();
        wm_expose_rect(card_rect());
        return true;
    }
    if (ev->code == KEY_BACKSPACE) {
        if (length) {
            password[--length] = '\0';
            wm_expose_rect(card_rect());
        }
        return true;
    }
    if (ev->ch >= 32 && ev->ch < 127 && length + 1 < sizeof(password)) {
        password[length++] = ev->ch;
        password[length] = '\0';
        wm_expose_rect(card_rect());
    }
    return true;
}

bool shell_lock_mouse(const mouse_event_t *ev)
{
    if (!locked)
        return false;
    if ((ev->pressed & MOUSE_LEFT) && rect_contains(button_rect(), ev->x, ev->y))
        try_unlock();
    return true;
}

bool shell_lock_tick(void)
{
    if (!locked)
        return false;
    uint64_t now = timer_ticks();
    if (now >= blink_at) {
        blink_at = now + 550;
        caret = !caret;
        wm_expose_rect(field_rect());
        return true;
    }
    return false;
}

void shell_draw_lock(void)
{
    if (!locked)
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t screen = rect_make(0, 0, gfx_width(), gfx_height());
    shell_draw_wallpaper_art(screen);

    rect_t c = card_rect();
    widget_panel(c, COLOR_PANEL, desktop_colors->frame);
    gfx_gradient_v(c.x + 1, c.y + 1, c.w - 2, 26, COLOR_TITLE_ACTIVE, COLOR_ACCENT_DARK);
    gfx_text_bold(c.x + 12, c.y + 5, "Ciel Locked", COLOR_ACCENT_TEXT);

    rtc_time_t now;
    rtc_read(&now);
    if (now.valid) {
        char clock[16];
        ksnprintf(clock, sizeof(clock), "%02u:%02u", now.hour, now.minute);
        gfx_text(c.x + c.w - gfx_text_width(clock) - 12, c.y + 5, clock, COLOR_ACCENT_TEXT);
    }

    const ciel_user_t *u = account_current();
    widget_icon(c.x + 24, c.y + 42, 40, ICON_USER);
    gfx_text_bold(c.x + 76, c.y + 44, u->display_name[0] ? u->display_name : u->username, COLOR_TEXT_DARK);
    gfx_text(c.x + 76, c.y + 64,
             denied ? "Incorrect password. Try again." :
             !account_installed() ? "Enter password to unlock (demo: 1234)" :
                                    "Enter password to unlock session",
             denied ? COLOR_DANGER : COLOR_TEXT_DIM);

    rect_t f = field_rect();
    gfx_fill_rect(f.x, f.y, f.w, f.h, COLOR_WINDOW_BG);
    gfx_rect(f.x, f.y, f.w, f.h, denied ? COLOR_DANGER : COLOR_ACCENT);
    char stars[40];
    unsigned shown = MIN(length, (unsigned)(sizeof(stars) - 1));
    for (unsigned i = 0; i < shown; i++)
        stars[i] = '*';
    stars[shown] = '\0';
    gfx_text(f.x + 8, f.y + (f.h - FONT_H) / 2, stars, COLOR_TEXT_DARK);
    if (caret) {
        int cx = f.x + 8 + gfx_text_width(stars);
        if (cx < f.x + f.w - 6)
            gfx_vline(cx, f.y + 6, f.h - 12, COLOR_TEXT_DARK);
    }

    rect_t b = button_rect();
    shell_draw_glossy_pill(b, COLOR_PANEL_LIGHT, desktop_colors->button,
                           COLOR_PANEL_LIGHT, COLOR_ACCENT_DARK);
    widget_text_centered(b, "Unlock", COLOR_TEXT_DARK);
}
