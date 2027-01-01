#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/lib/printf.h>
#include <ciel/preferences.h>

static bool     locked;
static char     password[128];
static unsigned length;
static bool     denied;
static bool     caret = true;
static uint64_t blink_at;

static rect_t card_rect(void)
{
    int w = 412, h = 224;
    return rect_make((gfx_width() - w) / 2, (gfx_height() - h) / 2 + 24, w, h);
}

static rect_t field_rect(void)
{
    rect_t c = card_rect();
    return rect_make(c.x + 24, c.y + 114, c.w - 48, 32);
}

static rect_t button_rect(void)
{
    rect_t c = card_rect();
    return rect_make(c.x + c.w - 122, c.y + c.h - 46, 98, 30);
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

static void draw_lock_clock(int cx, int top)
{
    rtc_time_t now;
    rtc_read(&now);
    if (!now.valid)
        return;
    char clock[20];
    if (preferences_ux() & CIEL_UX_CLOCK_12H) {
        unsigned h = now.hour % 12;
        if (!h)
            h = 12;
        ksnprintf(clock, sizeof(clock), "%u:%02u %s",
                  h, now.minute, now.hour >= 12 ? "PM" : "AM");
    } else {
        ksnprintf(clock, sizeof(clock), "%02u:%02u", now.hour, now.minute);
    }

    static const char *const months[] = {
        "", "January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"
    };
    char date[40];
    const char *m = (now.month >= 1 && now.month <= 12) ? months[now.month] : "";
    ksnprintf(date, sizeof(date), "%s %u, %u", m, now.day, now.year);

    int cw = gfx_text_bold_width(clock);
    int dw = gfx_text_width(date);
    int pill_w = MAX(cw, dw) + 48;
    rect_t pill = rect_make(cx - pill_w / 2, top, pill_w, 54);
    gfx_drop_shadow(pill, 4, 85);
    gfx_blend_rect(pill.x, pill.y, pill.w, pill.h, 0x060b14, 140);
    gfx_rect(pill.x, pill.y, pill.w, pill.h, desktop_colors->gloss);
    gfx_text_bold(cx - cw / 2, pill.y + 9, clock, 0xffffff);
    gfx_text_alpha(cx - dw / 2, pill.y + 30, date, 0xe8eef8, 220);
}

void shell_draw_lock(void)
{
    if (!locked)
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t screen = rect_make(0, 0, gfx_width(), gfx_height());
    shell_draw_wallpaper_art(screen);
    gfx_blend_rect(0, 0, screen.w, screen.h, 0x050912, 128);

    rect_t c = card_rect();
    draw_lock_clock(screen.w / 2, MAX(28, c.y - 78));

    gfx_drop_shadow(c, 6, 135);
    gfx_fill_rect(c.x, c.y, c.w, c.h, COLOR_PANEL);
    gfx_rect(c.x, c.y, c.w, c.h, desktop_colors->frame);

    /* Title strip */
    gfx_gradient_v(c.x + 1, c.y + 1, c.w - 2, 30, COLOR_TITLE_ACTIVE, desktop_colors->title_base);
    gfx_hline(c.x + 1, c.y + 1, c.w - 2, desktop_colors->gloss);
    widget_icon_name(c.x + 10, c.y + 7, 16, "lock");
    gfx_text_bold(c.x + 32, c.y + 7, "Session Locked", COLOR_ACCENT_TEXT);

    /* User avatar badge & identity */
    const ciel_user_t *u = account_current();
    rect_t av = rect_make(c.x + 24, c.y + 46, 52, 52);
    gfx_fill_rect(av.x, av.y, av.w, av.h, COLOR_PANEL_LIGHT);
    gfx_rect(av.x, av.y, av.w, av.h, COLOR_BORDER);
    widget_icon(av.x + 6, av.y + 6, 40, ICON_USER);

    gfx_text_bold(c.x + 90, c.y + 52,
                  u->display_name[0] ? u->display_name : u->username, COLOR_TEXT);
    gfx_text(c.x + 90, c.y + 74,
             denied ? "Incorrect password. Try again." :
             !account_installed() ? "Enter password to unlock (demo: 1234)" :
                                    "Enter your password to resume",
             denied ? COLOR_DANGER : COLOR_TEXT_DIM);

    /* Password input field with smooth dots */
    rect_t f = field_rect();
    gfx_fill_rect(f.x, f.y, f.w, f.h, COLOR_WINDOW_BG);
    gfx_rect(f.x, f.y, f.w, f.h, denied ? COLOR_DANGER : COLOR_ACCENT);
    gfx_rect(f.x + 1, f.y + 1, f.w - 2, f.h - 2,
             denied ? COLOR_DANGER : desktop_colors->bevel);

    unsigned max_dots = (unsigned)((f.w - 28) / 11);
    unsigned shown = MIN(length, max_dots);
    int dot_y = f.y + f.h / 2;
    for (unsigned i = 0; i < shown; i++)
        gfx_fill_circle(f.x + 14 + (int)i * 11, dot_y, 3, COLOR_TEXT);

    if (!length)
        gfx_text(f.x + 10, f.y + (f.h - FONT_H) / 2, "Password", COLOR_TEXT_DIM);
    if (caret) {
        int cx = length ? f.x + 12 + (int)shown * 11 : f.x + 10;
        if (cx < f.x + f.w - 8)
            gfx_vline(cx, f.y + 7, f.h - 14, COLOR_ACCENT);
    }

    /* Footer hint & primary Unlock button */
    gfx_hline(c.x + 1, c.y + c.h - 58, c.w - 2, COLOR_BORDER);
    gfx_text(c.x + 24, c.y + c.h - 38, "Press Enter to unlock", COLOR_TEXT_DIM);

    rect_t b = button_rect();
    gfx_gradient_v(b.x + 1, b.y + 1, b.w - 2, b.h - 2, COLOR_ACCENT, COLOR_ACCENT_DARK);
    gfx_rect(b.x, b.y, b.w, b.h, desktop_colors->frame);
    gfx_hline(b.x + 1, b.y + 1, b.w - 2, desktop_colors->gloss);
    int uw = gfx_text_bold_width("Unlock");
    gfx_text_bold(b.x + (b.w - uw) / 2, b.y + (b.h - FONT_H) / 2,
                  "Unlock", COLOR_ACCENT_TEXT);
}
