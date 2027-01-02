/* Pre-session UI. No application, desktop shortcut or window receives input
 * until the selected account owns the projected filesystem namespace. */
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/core/accounts.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/lib/string.h>
#include <ciel/sched/runloop.h>
#include <ciel/sched/thread.h>
#include <ciel/window_manager.h>

enum { USER, PASSWORD, SUBMIT, POWER, LAYOUT, CONTROLS, CONFIRM = CONTROLS, NONE = -1 };
enum { WIDTH = 488, HEIGHT = 186, ROW = 23, VISIBLE = 6 };
static const color_t white = 0xffffff, edge = 0x284879;

typedef struct {
    fs_node_t *auth;
    account_setup_t *setup;
    const char *notice;
    unsigned overflow[3];
    int x, y, focus, menu, selected, first, hover, hot;
    int users[32], count, user;
    unsigned length, excess, delay;
    char password[128], tip[CIEL_LOGIN_TIP_MAX + 1];
    uint64_t retry, blink;
    bool caret, denied, submit, dirty, background;
    kernel_thread_t *checking;
} login_t;

static int height(const login_t *s)
{
    return HEIGHT + (s->setup ? 127 : s->denied ? 38 : 0);
}

static rect_t control(const login_t *s, int id)
{
    int x = s->x, y = s->y;
    int footer = y + height(s) - 44;
    if (s->setup) {
        if (id == LAYOUT)
            return rect_make(x + 181, y + 46, 286, 28);
        y += 39;
    }
    switch (id) {
    case USER:     return rect_make(x + 181, y + 46, 286, 28);
    case PASSWORD: return rect_make(x + 181, y + 85, 286, 28);
    case CONFIRM:  return rect_make(x + 181, y + 124, 286, 28);
    case POWER:    return rect_make(x + 16, footer, 130, 30);
    case LAYOUT:   return rect_make(x + WIDTH - 210, footer, 88, 30);
    default:       return rect_make(x + WIDTH - 110, footer, 94, 30);
    }
}

static int items(const login_t *s)
{
    return s->menu == USER ? s->count : 2;
}

static rect_t menu_rect(const login_t *s)
{
    rect_t r = control(s, s->menu);
    r.y += r.h - 1;
    r.h = MIN(items(s), VISIBLE) * ROW + 4;
    if (s->menu == LAYOUT && !s->setup) {
        r.x -= 64;
        r.w += 64;
    }
    return r;
}

static const char *item(const login_t *s, int index)
{
    if (s->menu == LAYOUT)
        return index ? "Spanish (ES)" : "English (US)";
    if (s->menu == POWER)
        return index ? "Restart" : "Shut Down";
    return account_at(s->users[index])->username;
}

static void arrow(int x, int y)
{
    for (int i = 0; i < 5; i++)
        gfx_hline(x + i, y + i, 9 - i * 2, COLOR_TEXT);
}

static void button(rect_t r, bool hot, bool focus)
{
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, r.h - 2, white,
                   hot ? 0xaccff9 : 0xc4cede);
    gfx_rect(r.x, r.y, r.w, r.h, hot || focus ? edge : 0x68798e);
    gfx_bevel(r.x + 1, r.y + 1, r.w - 2, r.h - 2, white, 0xa0aec1);
    if (focus) {
        for (int x = 4; x < r.w - 4; x += 2) {
            gfx_pixel(r.x + x, r.y + 4, edge);
            gfx_pixel(r.x + x, r.y + r.h - 5, edge);
        }
        for (int y = 4; y < r.h - 4; y += 2) {
            gfx_pixel(r.x + 4, r.y + y, edge);
            gfx_pixel(r.x + r.w - 5, r.y + y, edge);
        }
    }
}

static void draw_menu(const login_t *s)
{
    rect_t r = menu_rect(s);
    widget_panel(r, white, edge);
    int count = items(s);
    for (int i = 0; i < MIN(count, VISIBLE); i++) {
        int n = s->first + i, y = r.y + 2 + i * ROW;
        bool active = n == (s->hover >= 0 ? s->hover : s->selected);
        if (active)
            gfx_fill_rect(r.x + 2, y, r.w - 4, ROW, COLOR_ACCENT_DARK);
        gfx_text(r.x + 8, y + 3, item(s, n), active ? white : COLOR_TEXT);
    }
    if (count > VISIBLE) {
        int h = r.h - 4;
        gfx_fill_rect(r.x + r.w - 8, r.y + 2, 6, h, COLOR_PANEL);
        gfx_fill_rect(r.x + r.w - 8, r.y + 2 + h * s->first / count, 6,
                      h * VISIBLE / count, COLOR_ACCENT);
    }
}

static void draw(login_t *s)
{
    int x = s->x, y = s->y, h = height(s);
    if (s->background) {
        gfx_clip_push(rect_make(x - 1, y - 1, WIDTH + 8, h + 84));
        shell_draw_wallpaper_art(rect_make(0, 0, gfx_width(), gfx_height()));
        gfx_clip_pop();
        gfx_blend_rect(x + 3, y + 4, WIDTH, h, 0x09275a, 75);
        s->background = false;
    }
    gfx_gradient_v(x + 1, y + 25, WIDTH - 2, h - 26, 0xe4ecf7, 0xc7d5e9);
    gfx_bevel(x + 1, y + 25, WIDTH - 2, h - 26, white, 0x93a7c2);
    gfx_gradient_v(x + 1, y + 1, WIDTH - 2, 9, 0xa1beed, 0x547bbd);
    gfx_gradient_v(x + 1, y + 10, WIDTH - 2, 15, 0x3864ae, 0x4e77b9);
    gfx_rect(x, y, WIDTH, h, 0x142f58);
    gfx_hline(x + 2, y + 1, WIDTH - 4, 0xdcecff);
    gfx_hline(x + 1, y + 24, WIDTH - 2, edge);
    widget_icon_name(x + 7, y + 5, 16, "lock");
    const char *title = s->setup ? "Ciel Setup  /  Create your administrator" : "Log in";
    widget_text_centered(rect_make(x + 1, y + 1, WIDTH, 26), title, edge);
    widget_text_centered(rect_make(x, y, WIDTH, 26), title, white);
    widget_icon_name(x + 24, y + 48, 48, "computer");
    widget_icon_name(x + 52, y + 76, 32, "lock");

    for (int id = USER; id < CONTROLS + !!s->setup; id++) {
        rect_t r = control(s, id);
        bool hot = s->hot == id || s->menu == id;
        bool focus = s->focus == id;
        if (id == USER || id == PASSWORD || id == CONFIRM) {
            const char *label = id == USER ? "User name" : id == PASSWORD ? "Password" : "Confirm";
            gfx_text(r.x - 14 - gfx_text_width(label), r.y + 6, label, COLOR_TEXT_DARK);
            gfx_fill_rect(r.x, r.y, r.w, r.h, white);
            gfx_bevel(r.x, r.y, r.w, r.h, 0x657993, white);
            gfx_rect(r.x + 1, r.y + 1, r.w - 2, r.h - 2,
                     focus ? COLOR_ACCENT : 0xc6ceda);
            if (id == USER && s->setup) {
                gfx_text(r.x + 8, r.y + 6, s->setup->name, COLOR_TEXT);
                if (focus && s->caret)
                    gfx_vline(r.x + 8 + gfx_text_width(s->setup->name), r.y + 5, 18, COLOR_TEXT);
            } else if (id == USER) {
                gfx_text(r.x + 8, r.y + 6, account_at(s->users[s->user])->username, COLOR_TEXT);
                button(rect_make(r.x + r.w - 26, r.y + 1, 25, 26), hot || focus, false);
                arrow(r.x + r.w - 18, r.y + 12);
            } else {
                unsigned length = s->setup ? strlen(id == PASSWORD ? s->setup->password :
                                                     s->setup->confirm) : s->length;
                int n = MIN(length, 33u);
                for (int j = 0; j < n; j++) {
                    gfx_fill_rect(r.x + 9 + j * 8, r.y + 11, 3, 5, COLOR_TEXT);
                    gfx_fill_rect(r.x + 8 + j * 8, r.y + 12, 5, 3, COLOR_TEXT);
                }
                if (focus && s->caret && !s->checking)
                    gfx_vline(r.x + 8 + n * 8, r.y + 5, 18, COLOR_TEXT);
            }
            continue;
        }
        button(r, hot, focus || (id == SUBMIT && s->focus == (s->setup ? CONFIRM : PASSWORD)));
        if (id == SUBMIT)
            widget_text_centered(r, s->setup ? "Create" : "Log in",
                                 s->checking || s->retry ? COLOR_TEXT_DIM : COLOR_TEXT_DARK);
        else {
            widget_icon_name(r.x + 10, r.y + 7, 16, id == POWER ? "power" : "keyboard");
            bool es = keyboard_get_layout() == KEYBOARD_LAYOUT_ES;
            if (id == LAYOUT && s->setup)
                gfx_text(x + 96, r.y + 6, "Keyboard", COLOR_TEXT_DARK);
            gfx_text(r.x + 33, r.y + 7, id == POWER ? "Shut Down" : s->setup ?
                     (es ? "Spanish (ES)" : "English (US)") : (es ? "ES" : "US"), COLOR_TEXT);
            arrow(r.x + r.w - 19, r.y + 13);
        }
    }
    if (s->setup) {
        gfx_text(x + 24, y + 204, "User name: a-z, then a-z, 0-9, hyphen or underscore.", COLOR_TEXT_DIM);
        gfx_text(x + 24, y + 226, s->notice ?: "Password: 4 to 127 characters.",
                 s->notice && !s->submit ? 0x932e20 : COLOR_ACCENT_DARK);
        gfx_text(x + 164, y + h - 37, "F2: Keyboard layout", COLOR_TEXT_DIM);
    } else if (s->denied) {
        widget_icon_name(x + 20, y + 121, 16, "warning");
        gfx_text(x + 44, y + 121, "Incorrect password. Please try again.", 0x932e20);
        if (*s->tip) {
            gfx_text(x + 44, y + 140, "Tip:", COLOR_ACCENT_DARK);
            gfx_text(x + 84, y + 140, s->tip, COLOR_TEXT);
        }
    } else if (s->checking)
        gfx_text(x + 181, y + 114, "Checking password...", COLOR_TEXT_DIM);
    else if (keyboard_mods() & KMOD_CAPS)
        gfx_text(x + 181, y + 114, "Caps Lock is on", COLOR_TEXT_DIM);
    gfx_hline(x + 15, y + h - 56, WIDTH - 30, 0x8fa3bb);
    gfx_hline(x + 15, y + h - 55, WIDTH - 30, white);
    if (s->menu != NONE)
        draw_menu(s);
    s->dirty = false;
}

static void clear_password(login_t *s)
{
    secret_clear(s->password, sizeof(s->password));
    s->length = s->excess = 0;
}

static void select_row(login_t *s, int row)
{
    s->hover = NONE;
    s->selected = CLAMP(row, 0, items(s) - 1);
    s->first = CLAMP(s->first, MAX(0, s->selected - VISIBLE + 1), s->selected);
}

static void activate(login_t *s)
{
    if (s->menu != NONE) {
        if (s->menu == POWER) {
            clear_password(s);
            desktop_shutdown(s->selected == 1);
        }
        if (s->menu == LAYOUT) {
            keyboard_layout_t layout = s->selected ? KEYBOARD_LAYOUT_ES : KEYBOARD_LAYOUT_US;
            if (keyboard_get_layout() != layout) {
                keyboard_set_layout(layout);
                clear_password(s);
                if (s->setup) {
                    secret_clear(s->setup->password, sizeof(s->setup->password));
                    secret_clear(s->setup->confirm, sizeof(s->setup->confirm));
                    s->overflow[1] = s->overflow[2] = 0;
                }
            }
        } else if (s->user != s->selected) {
            s->user = s->selected;
            clear_password(s);
            s->denied = false;
            s->tip[0] = 0;
        }
        s->focus = s->setup && !*s->setup->name ? USER : PASSWORD;
        s->menu = NONE;
        s->background = true;
    } else if (s->focus == PASSWORD || s->focus == SUBMIT) {
        if (!s->retry)
            s->submit = true;
    } else {
        s->menu = s->focus;
        s->first = 0;
        select_row(s, s->menu == USER ? s->user :
                   s->menu == LAYOUT && keyboard_get_layout() == KEYBOARD_LAYOUT_ES);
    }
}

static void input(login_t *s, key_event_t key)
{
    s->dirty = s->caret = true;
    s->blink = timer_ticks() + 550;
    if (key.code == KEY_ESCAPE || key.code == KEY_TAB) {
        if (s->menu != NONE) {
            s->menu = NONE;
            s->background = true;
            if (key.code == KEY_ESCAPE)
                s->focus = PASSWORD;
        } else if (key.code == KEY_ESCAPE) {
            clear_password(s);
            s->focus = PASSWORD;
        }
        if (key.code == KEY_TAB)
            s->focus = (s->focus + (key.mods & KMOD_SHIFT ? CONTROLS - 1 : 1)) % CONTROLS;
    } else if (key.code == KEY_ENTER || (key.ch == ' ' && s->focus != PASSWORD))
        activate(s);
    else if (s->menu != NONE) {
        if (key.code == KEY_UP || key.code == KEY_DOWN)
            select_row(s, s->selected + (key.code == KEY_DOWN ? 1 : -1));
        if (key.code == KEY_HOME || key.code == KEY_END)
            select_row(s, key.code == KEY_HOME ? 0 : items(s) - 1);
    } else if (key.code == KEY_UP || key.code == KEY_DOWN) {
        if (s->focus == PASSWORD)
            s->focus = USER;
        if (s->focus != SUBMIT)
            activate(s);
    } else if (s->focus == PASSWORD) {
        if (key.code == KEY_BACKSPACE) {
            if (s->excess)
                s->excess--;
            else if (s->length)
                s->password[--s->length] = 0;
        } else if (key.ch >= 32 && key.ch <= 126 && !(key.mods & KMOD_CTRL)) {
            if (s->length + 1 < sizeof(s->password))
                s->password[s->length++] = key.ch;
            else
                s->excess++;
        }
    }
}

static void pointer(login_t *s, mouse_event_t m)
{
    bool click = m.pressed & MOUSE_LEFT;
    if (s->menu != NONE) {
        rect_t r = menu_rect(s);
        int row = NONE;
        if (rect_contains(r, m.x, m.y) && m.y >= r.y + 2 && m.y < r.y + r.h - 2)
            row = s->first + (m.y - r.y - 2) / ROW;
        if (m.wheel) {
            select_row(s, s->selected - m.wheel);
            s->dirty = true;
        } else if (click && row != NONE) {
            s->selected = row;
            activate(s);
            s->dirty = true;
        } else if (click) {
            s->menu = NONE;
            s->dirty = s->background = true;
        } else if (s->hover != row) {
            s->hover = row;
            s->dirty = true;
        }
        return;
    }
    int hit = NONE;
    for (int i = 0; i < CONTROLS + !!s->setup; i++)
        if (rect_contains(control(s, i), m.x, m.y))
            hit = i;
    s->dirty |= hit != s->hot;
    s->hot = hit;
    if (click && hit != NONE) {
        s->focus = hit;
        s->dirty = s->caret = true;
        if (hit != PASSWORD && (!s->setup || (hit != USER && hit != CONFIRM)))
            activate(s);
    }
}

static void setup_input(login_t *s, key_event_t key)
{
    static const int order[] = {USER, PASSWORD, CONFIRM, SUBMIT, POWER, LAYOUT};
    s->dirty = s->caret = true;
    s->blink = timer_ticks() + 550;
    if (key.code == KEY_F2 && s->menu == NONE) {
        s->focus = LAYOUT;
        activate(s);
        return;
    }
    if (s->menu != NONE && key.code != KEY_TAB) {
        input(s, key);
        if (key.code == KEY_ESCAPE)
            s->focus = USER;
        return;
    }
    if (key.code == KEY_TAB) {
        s->menu = NONE;
        s->background = true;
        unsigned i = 0;
        while (order[i] != s->focus)
            i++;
        unsigned n = ARRAY_SIZE(order);
        s->focus = order[(i + (key.mods & KMOD_SHIFT ? n-1 : 1)) % n];
    } else if (key.code == KEY_ENTER) {
        if (s->focus == USER || s->focus == PASSWORD)
            s->focus = s->focus == USER ? PASSWORD : CONFIRM;
        else if (s->focus == CONFIRM)
            s->submit = true;
        else
            activate(s);
    } else if (s->focus == USER || s->focus == PASSWORD || s->focus == CONFIRM) {
        account_setup_t *f = s->setup;
        char *text = s->focus == USER ? f->name : s->focus == PASSWORD ? f->password : f->confirm;
        unsigned *extra = &s->overflow[s->focus == CONFIRM ? 2 : s->focus];
        unsigned n = strlen(text), limit = s->focus == USER ? sizeof(f->name) : sizeof(f->password);
        if (key.code == KEY_ESCAPE) {
            secret_clear(text, limit);
            *extra = 0;
        } else if (key.code == KEY_BACKSPACE && n) {
            if (*extra)
                (*extra)--;
            else
                text[n-1] = 0;
        } else if (key.ch >= 32 && key.ch <= 126 && !(key.mods & KMOD_CTRL)) {
            if (n + 1 < limit)
                text[n] = key.ch;
            else
                (*extra)++;
        }
        s->notice = *extra ? "Field full. Press Esc to clear it." : NULL;
    } else if (key.ch == ' ')
        activate(s);
}

#ifdef CIEL_RING3_DESKTOP
static void login_paint_band(void *ctx, rect_t band)
{
    login_t *s = ctx;
    (void)band;
    shell_draw_wallpaper_art(rect_make(0, 0, gfx_width(), gfx_height()));
    gfx_blend_rect(s->x + 3, s->y + 4, WIDTH, height(s), 0x09275a, 75);
    bool saved_bg = s->background;
    s->background = false;
    draw(s);
    s->background = saved_bg;
}
#endif

static void login_present(login_t *s, bool full)
{
#ifdef CIEL_RING3_DESKTOP
    if (gfx_info()->band_h > 0) {
        rect_t area = full ? rect_make(0, 0, gfx_width(), gfx_height())
                           : (s->dirty ? rect_make(s->x - 1, s->y - 1, WIDTH + 8, height(s) + 84)
                                       : (rect_t){0});
        s->dirty = false;
        s->background = false;
        compositor_present_custom(login_paint_band, s, area);
        return;
    }
#endif
    if (full) {
        gfx_clip_reset();
        shell_draw_wallpaper_art(rect_make(0, 0, gfx_width(), gfx_height()));
        draw(s);
    } else if (s->dirty) {
        draw(s);
    }
    compositor_present(false, false);
}

static void fit_login(login_t *s)
{
    if (!gfx_poll_window(timer_ticks()))
        return;
    s->x = (gfx_width() - WIDTH) / 2;
    s->y = (gfx_height() - height(s)) / 2 - (s->setup ? 0 : 8);
    s->background = s->dirty = true;
    mouse_set_bounds(gfx_width(), gfx_height());
    login_present(s, true);
}

void desktop_setup(account_setup_t *form)
{
    login_t s = {.setup = form, .x = (gfx_width() - WIDTH) / 2, .focus = USER,
                 .menu = NONE, .hot = NONE, .dirty = true, .background = true};
    s.y = (gfx_height() - height(&s)) / 2;
    mouse_set_bounds(gfx_width(), gfx_height());
    gfx_hide_cursor();
    login_present(&s, true);
    klog("[setup] administrator prompt (graphics)\n");
    for (;;) {
        kernel_loop_step(NULL, NULL);
        fit_login(&s);
        key_event_t key;
        mouse_event_t mouse;
        bool moved = false;
        while (!s.submit && keyboard_poll(&key))
            setup_input(&s, key);
        while (!s.submit && mouse_poll(&mouse)) {
            moved = true;
            pointer(&s, mouse);
        }
        if (s.submit) {
            s.notice = s.overflow[0] || s.overflow[1] || s.overflow[2] ?
                       "Field too long. Please try again." : account_setup_error(form);
            if (s.notice) {
                s.submit = false;
                s.focus = USER;
                memset(s.overflow, 0, sizeof(s.overflow));
                secret_clear(form, sizeof(*form));
                klog("[setup] invalid input\n");
            } else
                s.notice = "Creating account...";
            s.dirty = true;
        }
        if (timer_ticks() >= s.blink) {
            s.blink = timer_ticks() + 550;
            s.caret = !s.caret;
            s.dirty = true;
        }
        if (s.dirty || moved)
            login_present(&s, false);
        if (s.submit)
            return;
        arch_idle();
    }
}

static void verify(void *arg)
{
    login_t *s = arg;
    thread_exit_code(s->excess ? 0 : account_authenticate(s->auth, s->users[s->user], s->password));
}

int desktop_login(fs_node_t *auth)
{
    login_t s = { .auth = auth, .x = (gfx_width() - WIDTH) / 2,
        .y = (gfx_height() - HEIGHT) / 2 - 8, .menu = NONE, .hot = NONE,
        .focus = PASSWORD, .caret = true, .delay = 1, .background = true };
    for (unsigned i = 0; account_at(i); i++)
        if (!(account_at(i)->flags & CIEL_ACCOUNT_DISABLED))
            s.users[s.count++] = i;
    if (!s.count)
        return -1;
    mouse_set_bounds(gfx_width(), gfx_height());
    gfx_hide_cursor();
    login_present(&s, true);
    s.blink = timer_ticks() + 550;
    klog("[login] %spassword prompt (graphics)\n", auth ? "" : "demo ");
    for (;;) {
        kernel_loop_step(NULL, NULL);
        fit_login(&s);
        bool moved = false;
        key_event_t key;
        mouse_event_t mouse;
        while (keyboard_poll(&key))
            if (!s.checking && !s.submit)
                input(&s, key);
        while (mouse_poll(&mouse)) {
            moved = true;
            if (!s.checking && !s.submit)
                pointer(&s, mouse);
        }
        if (s.submit) {
            s.submit = s.denied = false;
            s.background = s.dirty = true;
            s.checking = thread_spawn_pinned("login", verify, &s);
            if (!s.checking) {
                clear_password(&s);
                return -1;
            }
        }
        uint64_t now = timer_ticks();
        if (s.checking && thread_state(s.checking) == THREAD_DEAD) {
            int result = thread_join(s.checking);
            s.checking = NULL;
            clear_password(&s);
            int index = s.users[s.user];
            if (result < 0)
                return -1;
            if (result) {
                klog("[login] authenticated uid=%u\n", account_at(index)->uid);
                return index;
            }
            account_tip(auth, index, s.tip);
            s.focus = PASSWORD;
            s.denied = s.dirty = s.background = true;
            s.retry = now + s.delay * 1000;
            s.delay = MIN(s.delay * 2, 16u);
            klog("[login] denied\n");
        }
        if (s.retry && now >= s.retry) {
            s.retry = 0;
            s.dirty = true;
            klog("[login] retry ready\n");
        }
        if (!s.checking && s.focus == PASSWORD && now >= s.blink) {
            s.caret = !s.caret;
            s.blink = now + 550;
            s.dirty = true;
        }
        if (s.dirty || moved)
            login_present(&s, false);
        arch_idle();
    }
}
