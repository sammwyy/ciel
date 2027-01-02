#include <ciel/msgbox.h>
#include <ciel/string.h>
#include <ciel/widgets.h>
#include <ciel/audio.h>
#include <stdlib.h>
#include <string.h>

#define MB_MAX_LINES   16u
#define MB_MAX_BUTTONS 15u
#define MB_LINE_H      18
#define MB_BTN_H       25
#define MB_BTN_GAP     8
#define MB_ICON_SIZE   32
#define MB_PAD_X       18
#define MB_PAD_TOP     16
#define MB_PAD_BOTTOM  14
#define MB_BODY_GAP    18
#define MB_CHIME_RATE  11025u

typedef struct {
    unsigned flag;
    const char *label;
} mb_button_spec_t;

static const mb_button_spec_t mb_specs[] = {
    { CIEL_MB_OK,          "OK" },
    { CIEL_MB_ACCEPT,      "Accept" },
    { CIEL_MB_YES,         "Yes" },
    { CIEL_MB_SAVE,        "Save" },
    { CIEL_MB_REPLACE,     "Replace" },
    { CIEL_MB_REPLACE_ALL, "Replace All" },
    { CIEL_MB_RETRY,       "Retry" },
    { CIEL_MB_SKIP,        "Skip" },
    { CIEL_MB_SKIP_ALL,    "Skip All" },
    { CIEL_MB_ALL,         "All" },
    { CIEL_MB_IGNORE,      "Ignore" },
    { CIEL_MB_NO,          "No" },
    { CIEL_MB_DISCARD,     "Discard" },
    { CIEL_MB_ABORT,       "Abort" },
    { CIEL_MB_CANCEL,      "Cancel" },
};

typedef struct {
    unsigned flag;
    const char *label;
    ciel_box_t box;
} mb_button_t;

typedef struct {
    const char *title;
    const char *icon_name;
    ciel_msgbox_icon_t icon;
    char lines[MB_MAX_LINES][96];
    unsigned line_count;
    mb_button_t buttons[MB_MAX_BUTTONS];
    unsigned button_count;
    unsigned focused;
    int hovered;
    int pressed;
    int btn_top;
    bool has_icon;
    unsigned result;
    bool done;
} msgbox_state_t;

/* 64-entry quarter-wave sine LUT scaled to [-32767, 32767] via symmetry. */
static const uint16_t sine_q[65] = {
        0,   804,  1608,  2410,  3212,  4011,  4808,  5602,
     6393,  7179,  7962,  8739,  9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767
};

static int16_t fast_sin(uint32_t phase)
{
    unsigned idx = (phase >> 24) & 0xffu;
    unsigned q = idx & 0x3fu;
    int32_t v;
    switch (idx >> 6) {
    case 0: v =  sine_q[q]; break;
    case 1: v =  sine_q[64u - q]; break;
    case 2: v = -(int32_t)sine_q[q]; break;
    default: v = -(int32_t)sine_q[64u - q]; break;
    }
    return (int16_t)v;
}

typedef struct {
    uint16_t freq;
    uint16_t ms;
    uint8_t gain; /* 0..100 */
} chime_note_t;

static int play_icon_chime(ciel_msgbox_icon_t icon)
{
    int ux = ciel_ioctl(0, CIEL_IOCTL_UX_GET, 0);
    if (ux > 0 && (ux & CIEL_UX_NO_CHIMES))
        return -1;
    static const chime_note_t info_seq[]     = { {523, 85, 34}, {659, 130, 32}, {0, 0, 0} };
    static const chime_note_t warn_seq[]     = { {440, 95, 42}, {0, 25, 0}, {370, 145, 40}, {0, 0, 0} };
    static const chime_note_t crit_seq[]     = { {246, 110, 50}, {0, 25, 0}, {185, 175, 48}, {0, 0, 0} };
    static const chime_note_t quest_seq[]    = { {494, 70, 32}, {587, 70, 32}, {740, 115, 34}, {0, 0, 0} };
    static const chime_note_t success_seq[]  = { {523, 70, 32}, {659, 70, 34}, {784, 140, 36}, {0, 0, 0} };

    const chime_note_t *seq = NULL;
    switch (icon) {
    case CIEL_MB_ICON_INFO:     seq = info_seq; break;
    case CIEL_MB_ICON_WARNING:  seq = warn_seq; break;
    case CIEL_MB_ICON_CRITICAL: seq = crit_seq; break;
    case CIEL_MB_ICON_QUESTION: seq = quest_seq; break;
    case CIEL_MB_ICON_SUCCESS:  seq = success_seq; break;
    default: return -1;
    }

    int ch = ciel_audio_open(MB_CHIME_RATE);
    if (ch < 0)
        return -1;

    int16_t buf[512]; /* 256 stereo frames */
    for (unsigned n = 0; seq[n].ms; n++) {
        unsigned total = (unsigned)seq[n].ms * MB_CHIME_RATE / 1000u;
        uint32_t step = seq[n].freq
                            ? (uint32_t)(((uint64_t)seq[n].freq << 32) / MB_CHIME_RATE)
                            : 0u;
        uint32_t step2 = step ? step * 2u : 0u;
        uint32_t phase = 0, phase2 = 0;
        unsigned attack = MB_CHIME_RATE / 200u; /* 5 ms soft attack */
        if (attack > total / 4u)
            attack = total / 4u;
        unsigned done = 0;
        while (done < total) {
            unsigned chunk = total - done;
            if (chunk > 256u)
                chunk = 256u;
            for (unsigned i = 0; i < chunk; i++) {
                unsigned pos = done + i;
                int32_t s = 0;
                if (step) {
                    int32_t env;
                    if (attack && pos < attack)
                        env = (int32_t)(pos * 256u / attack);
                    else
                        env = (int32_t)((total - pos) * 256u / (total - attack ? total - attack : 1u));
                    /* Quadratic decay for a bell-like envelope */
                    env = (env * env) >> 8;
                    int32_t wave = (int32_t)fast_sin(phase) * 3 + (int32_t)fast_sin(phase2);
                    wave >>= 2;
                    s = (wave * env * (int32_t)seq[n].gain) / (256 * 100);
                    phase += step;
                    phase2 += step2;
                }
                buf[i * 2] = (int16_t)s;
                buf[i * 2 + 1] = (int16_t)s;
            }
            if (ciel_audio_write(ch, buf, chunk) < 0)
                break;
            done += chunk;
        }
    }
    return ch;
}

static const char *default_icon_name(ciel_msgbox_icon_t icon)
{
    switch (icon) {
    case CIEL_MB_ICON_INFO:     return "info";
    case CIEL_MB_ICON_WARNING:  return "warning";
    case CIEL_MB_ICON_CRITICAL: return "error";
    case CIEL_MB_ICON_QUESTION: return "question";
    case CIEL_MB_ICON_SUCCESS:  return "info";
    default:                    return "";
    }
}

static void wrap_body(msgbox_state_t *st, const char *body, int max_px)
{
    st->line_count = 0;
    if (!body || !*body)
        return;
    const font_t *f = font_ui();
    const char *p = body;
    while (*p && st->line_count < MB_MAX_LINES) {
        if (*p == '\n') {
            st->lines[st->line_count++][0] = '\0';
            p++;
            continue;
        }
        char *dst = st->lines[st->line_count];
        size_t cap = sizeof(st->lines[0]) - 1;
        size_t len = 0;
        size_t last_space = 0;
        while (*p && *p != '\n' && len < cap) {
            char ch = *p;
            dst[len] = ch;
            dst[len + 1] = '\0';
            if (ch == ' ' || ch == '\t')
                last_space = len;
            if ((int)font_measure(f, dst, len + 1) > max_px && len > 0) {
                if (last_space > 0) {
                    dst[last_space] = '\0';
                    p -= (len - last_space);
                    while (*p == ' ' || *p == '\t')
                        p++;
                } else {
                    dst[len] = '\0';
                }
                len = 0;
                break;
            }
            len++;
            p++;
        }
        if (len > 0) {
            dst[len] = '\0';
            if (*p == '\n')
                p++;
        }
        st->line_count++;
    }
}

static bool point_in_box(ciel_box_t b, int x, int y)
{
    return x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height;
}

static void draw_success_badge(ciel_canvas_t *c, int ox, int oy)
{
    const int r = 13;
    const int cx = ox + 16;
    const int cy = oy + 16;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= (r - 1) * (r - 1))
                ciel_canvas_fill(c, cx + dx, cy + dy, 1, 1,
                                 dy < 0 ? 0x38b757u : 0x249642u);
            else if (d2 <= r * r)
                ciel_canvas_fill(c, cx + dx, cy + dy, 1, 1, 0x1a7432u);
        }
    }
    for (int i = 0; i <= 4; i++)
        ciel_canvas_fill(c, cx - 6 + i, cy + i, 2, 2, 0xffffffu);
    for (int i = 0; i <= 8; i++)
        ciel_canvas_fill(c, cx - 2 + i, cy + 4 - i, 2, 2, 0xffffffu);
}

static void msgbox_layout(ciel_widget_view_t *view, void *ctx)
{
    msgbox_state_t *st = (msgbox_state_t *)ctx;
    int w = (int)view->width;
    int h = (int)view->height;
    const font_t *f = font_ui();

    int widths[MB_MAX_BUTTONS];
    int total_row_w = 0;
    for (unsigned i = 0; i < st->button_count; i++) {
        int tw = (int)font_measure(f, st->buttons[i].label, strlen(st->buttons[i].label));
        int bw = tw + 24;
        if (bw < 72)
            bw = 72;
        widths[i] = bw;
        total_row_w += bw + (i ? MB_BTN_GAP : 0);
    }

    int pad = MB_PAD_X;
    int max_row_w = w - pad * 2;
    unsigned row_split = st->button_count;
    int row_count = 1;
    if (total_row_w > max_row_w && st->button_count > 1) {
        row_count = 2;
        row_split = (st->button_count + 1u) / 2u;
    }

    int btns_h = row_count * MB_BTN_H + (row_count - 1) * 6;
    st->btn_top = h - MB_PAD_BOTTOM - btns_h;

    for (int row = 0; row < row_count; row++) {
        unsigned start = row == 0 ? 0u : row_split;
        unsigned end = row == 0 ? row_split : st->button_count;
        int rw = 0;
        for (unsigned i = start; i < end; i++)
            rw += widths[i] + (i > start ? MB_BTN_GAP : 0);
        int x = w - pad - rw;
        if (x < pad)
            x = pad;
        int y = st->btn_top + row * (MB_BTN_H + 6);
        for (unsigned i = start; i < end; i++) {
            st->buttons[i].box = (ciel_box_t){ x, y, widths[i], MB_BTN_H };
            x += widths[i] + MB_BTN_GAP;
        }
    }
}

static void msgbox_paint(ciel_widget_view_t *view, ciel_canvas_t *c, void *ctx)
{
    msgbox_state_t *st = (msgbox_state_t *)ctx;
    const ciel_gui_theme_t *t = c->theme;
    int w = (int)view->width;
    int h = (int)view->height;

    /* Unified native dialog panel background */
    ciel_canvas_fill(c, 0, 0, w, h, t->panel);

    int text_x = MB_PAD_X;
    int text_h = (int)st->line_count * MB_LINE_H;
    int area_h = st->btn_top - MB_PAD_TOP - MB_BODY_GAP + MB_PAD_TOP;
    int content_h = text_h > (st->has_icon ? MB_ICON_SIZE : 0)
                        ? text_h : (st->has_icon ? MB_ICON_SIZE : 0);
    int content_top = (area_h - content_h) / 2;
    if (content_top < MB_PAD_TOP)
        content_top = MB_PAD_TOP;

    if (st->has_icon) {
        int icon_y = st->line_count <= 2
                         ? content_top + (content_h - MB_ICON_SIZE) / 2
                         : content_top;
        if (st->icon == CIEL_MB_ICON_SUCCESS && (!st->icon_name || !*st->icon_name))
            draw_success_badge(c, MB_PAD_X, icon_y);
        else
            ciel_canvas_icon(c, st->icon_name, MB_PAD_X, icon_y, MB_ICON_SIZE);
        text_x = MB_PAD_X + MB_ICON_SIZE + 14;
    }

    int y = content_top + (content_h - text_h) / 2;
    if (y < MB_PAD_TOP)
        y = MB_PAD_TOP;
    int max_tw = w - text_x - MB_PAD_X;
    for (unsigned i = 0; i < st->line_count; i++) {
        ciel_canvas_text(c, text_x, y, max_tw, st->lines[i], t->foreground);
        y += MB_LINE_H;
    }

    for (unsigned i = 0; i < st->button_count; i++) {
        ciel_box_t b = st->buttons[i].box;
        bool active = (i == st->focused) || ((int)i == st->hovered) || ((int)i == st->pressed);
        ciel_canvas_button(c, b.x, b.y, b.width, b.height, st->buttons[i].label, active);
    }
}

unsigned ciel_msgbox_ex(const char *title, const char *body,
                        unsigned buttons, ciel_msgbox_icon_t icon,
                        const char *custom_icon)
{
    if (!buttons)
        buttons = CIEL_MB_OK;

    msgbox_state_t *st = calloc(1, sizeof(*st));
    ciel_widget_view_t *view = calloc(1, sizeof(*view));
    if (!st || !view) {
        free(st);
        free(view);
        return (buttons & CIEL_MB_CANCEL) ? CIEL_MB_CANCEL : CIEL_MB_NONE;
    }

    st->title = (title && *title) ? title : "Message";
    st->icon = icon;
    st->hovered = -1;
    st->pressed = -1;
    if (custom_icon && *custom_icon) {
        st->icon_name = custom_icon;
        st->has_icon = true;
    } else if (icon == CIEL_MB_ICON_SUCCESS) {
        st->icon_name = "";
        st->has_icon = true;
    } else if (icon != CIEL_MB_ICON_NONE) {
        st->icon_name = default_icon_name(icon);
        st->has_icon = true;
    }

    for (unsigned i = 0; i < sizeof(mb_specs) / sizeof(mb_specs[0]); i++) {
        if (buttons & mb_specs[i].flag) {
            st->buttons[st->button_count].flag = mb_specs[i].flag;
            st->buttons[st->button_count].label = mb_specs[i].label;
            st->button_count++;
        }
    }
    if (!st->button_count) {
        st->buttons[0].flag = CIEL_MB_OK;
        st->buttons[0].label = "OK";
        st->button_count = 1;
    }

    const font_t *f = font_ui();
    int btn_row_w = MB_PAD_X * 2;
    for (unsigned i = 0; i < st->button_count; i++) {
        int bw = (int)font_measure(f, st->buttons[i].label, strlen(st->buttons[i].label)) + 24;
        if (bw < 72)
            bw = 72;
        btn_row_w += bw + (i ? MB_BTN_GAP : 0);
    }

    int text_pad_left = st->has_icon ? (MB_PAD_X + MB_ICON_SIZE + 14) : MB_PAD_X;
    int max_win_w = 456;
    wrap_body(st, body ? body : "", max_win_w - text_pad_left - MB_PAD_X - 4);

    int widest = 0;
    for (unsigned i = 0; i < st->line_count; i++) {
        int lw = (int)font_measure(f, st->lines[i], strlen(st->lines[i]));
        if (lw > widest)
            widest = lw;
    }
    int title_w = (int)font_measure(f, st->title, strlen(st->title)) + 64;
    int win_w = widest + text_pad_left + MB_PAD_X + 8;
    if (win_w < 296)
        win_w = 296;
    if (win_w < btn_row_w + 4)
        win_w = btn_row_w + 4;
    if (win_w < title_w)
        win_w = title_w;
    if (win_w > max_win_w)
        win_w = max_win_w;

    int btn_rows = (btn_row_w > win_w - 4 && st->button_count > 1) ? 2 : 1;
    int btns_h = btn_rows * MB_BTN_H + (btn_rows - 1) * 6;
    int text_h = (int)st->line_count * MB_LINE_H;
    int content_h = text_h > (st->has_icon ? MB_ICON_SIZE : 0)
                        ? text_h : (st->has_icon ? MB_ICON_SIZE : 0);
    int client_h = MB_PAD_TOP + content_h + MB_BODY_GAP + btns_h + MB_PAD_BOTTOM;
    int win_h = client_h + 26;
    if (win_h < 126)
        win_h = 126;
    if (win_h > 340)
        win_h = 340;

    if (ciel_widget_open(view, st->title, (unsigned)win_w, (unsigned)win_h) < 0) {
        free(st);
        free(view);
        return (buttons & CIEL_MB_CANCEL) ? CIEL_MB_CANCEL : CIEL_MB_NONE;
    }

    ciel_window_type_t wtype = {
        .handle = view->handle,
        .type = CIEL_WIN_DIALOG,
        .x = -1,
        .y = -1,
    };
    const char *tb_icon = (st->icon_name && *st->icon_name)
                              ? st->icon_name
                              : default_icon_name(icon);
    if (tb_icon && *tb_icon)
        ciel_strlcpy(wtype.icon, tb_icon, sizeof(wtype.icon));
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_TYPE, (unsigned)(uintptr_t)&wtype);
    ciel_gui_hover(view->handle, CIEL_GUI_SURFACE_MAX_HEIGHT);

    view->on_layout = msgbox_layout;
    view->on_paint = msgbox_paint;
    view->context = st;
    view->dirty = true;
    ciel_widget_flush(view);

    int audio_ch = play_icon_chime(icon);

    ciel_gui_event_t ev;
    while (!st->done && ciel_widget_pump(view, &ev) > 0) {
        if (ev.type == CIEL_GUI_CLOSE) {
            st->result = (buttons & CIEL_MB_CANCEL) ? CIEL_MB_CANCEL : CIEL_MB_NONE;
            st->done = true;
        } else if (ev.type == CIEL_GUI_HOVER || ev.type == CIEL_GUI_BLUR) {
            int hit = -1;
            if (ev.type == CIEL_GUI_HOVER) {
                for (unsigned i = 0; i < st->button_count; i++) {
                    if (point_in_box(st->buttons[i].box, ev.x, ev.y)) {
                        hit = (int)i;
                        break;
                    }
                }
            }
            if (hit != st->hovered) {
                st->hovered = hit;
                view->dirty = true;
            }
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.code == CIEL_KEY_ESCAPE) {
                st->result = (buttons & CIEL_MB_CANCEL) ? CIEL_MB_CANCEL : CIEL_MB_NONE;
                st->done = true;
            } else if (ev.code == CIEL_KEY_ENTER || ev.ch == ' ') {
                st->result = st->buttons[st->focused].flag;
                st->done = true;
            } else if (ev.code == CIEL_KEY_TAB || ev.code == CIEL_KEY_RIGHT) {
                if ((ev.mods & CIEL_MOD_SHIFT) && ev.code == CIEL_KEY_TAB)
                    st->focused = (st->focused + st->button_count - 1u) % st->button_count;
                else
                    st->focused = (st->focused + 1u) % st->button_count;
                view->dirty = true;
            } else if (ev.code == CIEL_KEY_LEFT) {
                st->focused = (st->focused + st->button_count - 1u) % st->button_count;
                view->dirty = true;
            }
        } else if (ev.type == CIEL_GUI_MOUSE) {
            if (ev.code & CIEL_GUI_MOUSE_LEFT) {
                for (unsigned i = 0; i < st->button_count; i++) {
                    if (point_in_box(st->buttons[i].box, ev.x, ev.y)) {
                        st->focused = i;
                        st->pressed = (int)i;
                        view->dirty = true;
                        break;
                    }
                }
            }
            if (((ev.mods >> 8) & CIEL_GUI_MOUSE_LEFT) && st->pressed >= 0) {
                int p = st->pressed;
                st->pressed = -1;
                if (point_in_box(st->buttons[p].box, ev.x, ev.y)) {
                    st->result = st->buttons[p].flag;
                    st->done = true;
                } else {
                    view->dirty = true;
                }
            }
        }
        if (!st->done && view->dirty)
            ciel_widget_flush(view);
    }

    if (audio_ch >= 0)
        ciel_audio_control(audio_ch, CIEL_AUDIO_CLOSE);
    unsigned result = st->result;
    ciel_widget_close(view);
    free(st);
    free(view);
    return result;
}

unsigned ciel_msgbox(const char *title, const char *body,
                     unsigned buttons, ciel_msgbox_icon_t icon)
{
    return ciel_msgbox_ex(title, body, buttons, icon, NULL);
}
