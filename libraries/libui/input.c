#include <ciel/string.h>
#include <ciel/widgets.h>

void ciel_input_begin(ciel_input_edit_t *e, const char *text, bool select_all)
{
    unsigned n = strlen(text);
    *e = (ciel_input_edit_t){.caret = n, .anchor = select_all ? 0 : n};
}

static unsigned visible(ciel_input_edit_t *e, ciel_box_t b, unsigned n)
{
    unsigned cols = b.width > 13 ? (b.width - 13) / 8 : 0;
    if (e->caret > n)
        e->caret = n;
    if (e->anchor > n)
        e->anchor = n;
    if (e->first > e->caret)
        e->first = e->caret;
    if (e->caret - e->first > cols)
        e->first = e->caret - cols;
    if (n - e->first < cols)
        e->first = n > cols ? n - cols : 0;
    return cols;
}

void ciel_canvas_input(ciel_canvas_t *c, ciel_box_t b, const char *text,
                       ciel_input_edit_t *e, bool focused)
{
    const ciel_gui_theme_t *t = c->theme;
    unsigned n = strlen(text), cols = visible(e, b, n);
    int x = b.x + 6, y = b.y + (b.height - 16) / 2;
    ciel_canvas_fill(c, b.x, b.y, b.width, b.height, t->surface);
    ciel_canvas_frame(c, b.x, b.y, b.width, b.height, focused ? t->accent : t->border);
    unsigned lo = e->anchor < e->caret ? e->anchor : e->caret;
    unsigned hi = e->anchor > e->caret ? e->anchor : e->caret;
    for (unsigned i = e->first; i < n && i - e->first < cols;) {
        unsigned end = i + 1;
        bool selected = focused && i >= lo && i < hi;
        while (end < n && end - e->first < cols && end - i < 96 &&
               end != lo && end != hi)
            end++;
        int width = (end - i) * 8;
        if (selected)
            ciel_canvas_fill(c, x, y - 1, width, 18, t->selection);
        ciel_canvas_text(c, x, y, width, text + i, selected ? t->accent_text : t->foreground);
        x += width;
        i = end;
    }
    if (focused && lo == hi && b.width >= 13)
        ciel_canvas_fill(c, b.x + 6 + (e->caret - e->first) * 8, y, 1, 16, t->foreground);
}

static bool replace(ciel_input_edit_t *e, char *text, unsigned cap, unsigned n,
                    unsigned lo, unsigned hi, const char *src, unsigned bytes)
{
    if (bytes >= cap - (n - (hi - lo)))
        return true;
    memmove(text + lo + bytes, text + hi, n - hi + 1);
    if (bytes)
        memcpy(text + lo, src, bytes);
    e->anchor = e->caret = lo + bytes;
    return true;
}

bool ciel_input_event(ciel_input_edit_t *e, ciel_box_t b, char *text, unsigned cap,
                      const ciel_gui_event_t *ev)
{
    unsigned n = strlen(text);
    if (n >= cap)
        return false;
    unsigned cols = visible(e, b, n);
    if (ev->type == CIEL_GUI_BLUR)
        e->dragging = false;
    if (ev->type == CIEL_GUI_MOUSE) {
        bool down = ev->code & CIEL_GUI_MOUSE_LEFT;
        if (down) {
            e->dragging = ev->x >= b.x && ev->x < b.x + b.width &&
                          ev->y >= b.y && ev->y < b.y + b.height;
        }
        if (!e->dragging)
            return false;
        int col = (ev->x - b.x - 2) / 8;
        int at = (int)e->first + (col < 0 ? -1 : col > (int)cols ? (int)cols + 1 : col);
        e->caret = at < 0 ? 0 : (unsigned)at > n ? n : (unsigned)at;
        if (down && !(CIEL_MOUSE_KEYS(ev->mods) & CIEL_MOD_SHIFT))
            e->anchor = e->caret;
        else if (!down && !(ev->mods & CIEL_GUI_MOUSE_LEFT))
            e->dragging = false;
        return true;
    }
    if (ev->type != CIEL_GUI_KEY)
        return false;
    unsigned lo = e->anchor < e->caret ? e->anchor : e->caret;
    unsigned hi = e->anchor > e->caret ? e->anchor : e->caret;
    bool extend = ev->mods & CIEL_MOD_SHIFT;
    if (ev->mods & CIEL_MOD_CTRL) {
        switch (ev->ch | 32) {
        case 'a':
            e->anchor = 0;
            e->caret = n;
            return true;
        case 'c':
        case 'x':
            if (hi > lo && !ciel_clipboard_set(text + lo, hi - lo, CIEL_CLIPBOARD_TEXT) &&
                (ev->ch | 32) == 'x')
                return replace(e, text, cap, n, lo, hi, NULL, 0);
            return true;
        case 'v': {
            char data[CIEL_CLIPBOARD_MAX];
            unsigned kind;
            int bytes = ciel_clipboard_get(data, sizeof(data), &kind);
            if (bytes <= 0 || kind != CIEL_CLIPBOARD_TEXT)
                return true;
            unsigned len = 0;
            while (len < (unsigned)bytes && (unsigned char)data[len] >= 32)
                len++;
            return !len || replace(e, text, cap, n, lo, hi, data, len);
        }
        default: return false;
        }
    }
    switch (ev->code) {
    case CIEL_KEY_HOME: e->caret = 0; break;
    case CIEL_KEY_END: e->caret = n; break;
    case CIEL_KEY_LEFT:
        if (!extend && lo != hi) e->caret = lo;
        else if (e->caret) e->caret--;
        break;
    case CIEL_KEY_RIGHT:
        if (!extend && lo != hi) e->caret = hi;
        else if (e->caret < n) e->caret++;
        break;
    case CIEL_KEY_BACKSPACE:
    case CIEL_KEY_DELETE:
        if (lo == hi) {
            if (ev->code == CIEL_KEY_BACKSPACE && lo)
                lo--;
            else if (ev->code == CIEL_KEY_DELETE && hi < n)
                hi++;
        }
        return replace(e, text, cap, n, lo, hi, NULL, 0);
    default: {
        if (ev->ch < 32 || ev->ch > 126)
            return false;
        char ch = ev->ch;
        return replace(e, text, cap, n, lo, hi, &ch, 1);
    }
    }
    if (!extend)
        e->anchor = e->caret;
    return true;
}
