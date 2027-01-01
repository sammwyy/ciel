#include <ciel/string.h>
#include <ciel/text.h>
#include <ciel/widgets.h>

enum { UNDO_SLOTS = 4, UNDO_CAP = 256 };
typedef struct {
    const ciel_input_edit_t *owner;
    char prev[UNDO_CAP], redo[UNDO_CAP];
    unsigned prev_caret, prev_anchor;
    unsigned redo_caret, redo_anchor;
    bool has_undo, has_redo;
} input_undo_t;

static input_undo_t undo_ring[UNDO_SLOTS];
static unsigned undo_next;

static input_undo_t *find_undo(const ciel_input_edit_t *e, bool create)
{
    for (unsigned i = 0; i < UNDO_SLOTS; i++)
        if (undo_ring[i].owner == e)
            return &undo_ring[i];
    if (!create)
        return NULL;
    input_undo_t *u = &undo_ring[undo_next++ % UNDO_SLOTS];
    memset(u, 0, sizeof(*u));
    u->owner = e;
    return u;
}

static void save_undo(const ciel_input_edit_t *e, const char *text)
{
    input_undo_t *u = find_undo(e, true);
    ciel_strlcpy(u->prev, text, sizeof(u->prev));
    u->prev_caret = e->caret;
    u->prev_anchor = e->anchor;
    u->has_undo = true;
    u->has_redo = false;
}

static bool is_word_byte(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c >= 0x80;
}

static unsigned word_left(const char *text, unsigned pos)
{
    while (pos > 0 && !is_word_byte((unsigned char)text[pos - 1]))
        pos = ciel_utf8_prev(text, pos);
    while (pos > 0 && is_word_byte((unsigned char)text[pos - 1]))
        pos = ciel_utf8_prev(text, pos);
    return pos;
}

static unsigned word_right(const char *text, unsigned n, unsigned pos)
{
    while (pos < n && is_word_byte((unsigned char)text[pos]))
        pos += ciel_utf8_offset(text + pos, n - pos, 1);
    while (pos < n && !is_word_byte((unsigned char)text[pos]))
        pos += ciel_utf8_offset(text + pos, n - pos, 1);
    return pos;
}

static void select_word_at(const char *text, unsigned n, unsigned pos,
                           unsigned *lo, unsigned *hi)
{
    if (!n) {
        *lo = *hi = 0;
        return;
    }
    if (pos >= n)
        pos = ciel_utf8_prev(text, n);
    bool want = is_word_byte((unsigned char)text[pos]);
    unsigned a = pos, b = pos + ciel_utf8_offset(text + pos, n - pos, 1);
    while (a > 0 && is_word_byte((unsigned char)text[a - 1]) == want)
        a = ciel_utf8_prev(text, a);
    while (b < n && is_word_byte((unsigned char)text[b]) == want)
        b += ciel_utf8_offset(text + b, n - b, 1);
    *lo = a;
    *hi = b;
}

void ciel_input_begin(ciel_input_edit_t *e, const char *text, bool select_all)
{
    unsigned n = strlen(text);
    *e = (ciel_input_edit_t){.caret = n, .anchor = select_all ? 0 : n};
    input_undo_t *u = find_undo(e, false);
    if (u)
        u->owner = NULL;
}

static unsigned visible(ciel_input_edit_t *e, ciel_box_t b, unsigned n, const char *text)
{
    unsigned cols = b.width > 13 ? (b.width - 13) / 8 : 0;
    if (e->caret > n)
        e->caret = n;
    if (e->anchor > n)
        e->anchor = n;
    unsigned last = e->caret;
    if (e->first <= e->caret) {
        unsigned end = e->first + ciel_utf8_offset(text + e->first, n - e->first, cols);
        if (end >= e->caret && end < n)
            return cols;
        if (end == n)
            last = n;
    }
    e->first = last;
    for (unsigned i = 0; i < cols && e->first; i++)
        e->first = ciel_utf8_prev(text, e->first);
    return cols;
}

void ciel_canvas_input(ciel_canvas_t *c, ciel_box_t b, const char *text,
                       ciel_input_edit_t *e, bool focused)
{
    const ciel_gui_theme_t *t = c->theme;
    unsigned n = strlen(text), cols = visible(e, b, n, text);
    int x = b.x + 6, y = b.y + (b.height - 16) / 2;
    ciel_canvas_fill(c, b.x, b.y, b.width, b.height, t->surface);
    ciel_canvas_frame(c, b.x, b.y, b.width, b.height, focused ? t->accent : t->border);
    const font_t *saved_font = c->font;
    c->font = font_monospace();
    unsigned lo = e->anchor < e->caret ? e->anchor : e->caret;
    unsigned hi = e->anchor > e->caret ? e->anchor : e->caret;
    for (unsigned i = e->first; i < n && cols;) {
        unsigned end = i < lo ? lo : i < hi ? hi : n;
        bool selected = focused && i >= lo && i < hi;
        unsigned cells = ciel_utf8_cells(text + i, end - i);
        if (cells > cols)
            cells = cols;
        cols -= cells;
        int width = cells * 8;
        if (selected)
            ciel_canvas_fill(c, x, y - 1, width, 18, t->selection);
        ciel_canvas_text(c, x, y, width, text + i, selected ? t->accent_text : t->foreground);
        x += width;
        i = end;
    }
    c->font = saved_font;
    if (focused && lo == hi && b.width >= 13)
        ciel_canvas_fill(c, b.x + 6 + ciel_utf8_cells(text + e->first, e->caret - e->first) * 8,
                         y, 1, 16, t->foreground);
}

static bool replace(ciel_input_edit_t *e, char *text, unsigned cap, unsigned n,
                    unsigned lo, unsigned hi, const char *src, unsigned bytes)
{
    if (bytes >= cap - (n - (hi - lo)))
        return true;
    save_undo(e, text);
    memmove(text + lo + bytes, text + hi, n - hi + 1);
    if (bytes)
        memcpy(text + lo, src, bytes);
    if (e->first > lo)
        e->first = lo;
    unsigned end = lo + bytes;
    /* Inserting a base before existing marks can join across the edit. */
    if (end && (uint8_t)text[end] >= 128) {
        unsigned start = ciel_utf8_prev(text, end);
        end = start + ciel_utf8_offset(text + start, n - (hi - lo) + bytes - start, 1);
    }
    e->anchor = e->caret = end;
    return true;
}

static bool apply_undo(ciel_input_edit_t *e, char *text, unsigned cap, bool redo)
{
    input_undo_t *u = find_undo(e, false);
    if (!u)
        return true;
    if (!redo) {
        if (!u->has_undo)
            return true;
        ciel_strlcpy(u->redo, text, sizeof(u->redo));
        u->redo_caret = e->caret;
        u->redo_anchor = e->anchor;
        u->has_redo = true;
        ciel_strlcpy(text, u->prev, cap);
        unsigned n = strlen(text);
        e->caret = u->prev_caret <= n ? u->prev_caret : n;
        e->anchor = u->prev_anchor <= n ? u->prev_anchor : n;
        e->first = 0;
        u->has_undo = false;
        return true;
    }
    if (!u->has_redo)
        return true;
    ciel_strlcpy(u->prev, text, sizeof(u->prev));
    u->prev_caret = e->caret;
    u->prev_anchor = e->anchor;
    u->has_undo = true;
    ciel_strlcpy(text, u->redo, cap);
    unsigned n = strlen(text);
    e->caret = u->redo_caret <= n ? u->redo_caret : n;
    e->anchor = u->redo_anchor <= n ? u->redo_anchor : n;
    e->first = 0;
    u->has_redo = false;
    return true;
}

bool ciel_input_event(ciel_input_edit_t *e, ciel_box_t b, char *text, unsigned cap,
                      const ciel_gui_event_t *ev)
{
    unsigned n = strlen(text);
    if (n >= cap)
        return false;
    unsigned cols = visible(e, b, n, text);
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
        unsigned pos = col < 0 ? ciel_utf8_prev(text, e->first) :
            e->first + ciel_utf8_offset(text + e->first, n - e->first,
                                        (unsigned)col > cols ? cols + 1 : (unsigned)col);
        if (down) {
            ciel_load_info_t clock;
            uint32_t now = ciel_loadinfo(&clock) == 0 ? clock.uptime_ms : 0;
            int dx = ev->x - e->click_x;
            if (dx < 0)
                dx = -dx;
            if (now && now - e->last_click_ms < 450 && dx <= 8)
                e->clicks = e->clicks < 3 ? (uint8_t)(e->clicks + 1) : 1;
            else
                e->clicks = 1;
            e->last_click_ms = now;
            e->click_x = (int16_t)ev->x;
            if (e->clicks == 2) {
                unsigned lo = pos, hi = pos;
                select_word_at(text, n, pos, &lo, &hi);
                e->anchor = lo;
                e->caret = hi;
                e->dragging = false;
                return true;
            }
            if (e->clicks == 3) {
                e->anchor = 0;
                e->caret = n;
                e->dragging = false;
                return true;
            }
            e->caret = pos;
            if (!(CIEL_MOUSE_KEYS(ev->mods) & CIEL_MOD_SHIFT))
                e->anchor = e->caret;
        } else {
            e->caret = pos;
            if (!(ev->mods & CIEL_GUI_MOUSE_LEFT))
                e->dragging = false;
        }
        return true;
    }
    if (ev->type != CIEL_GUI_KEY)
        return false;
    unsigned lo = e->anchor < e->caret ? e->anchor : e->caret;
    unsigned hi = e->anchor > e->caret ? e->anchor : e->caret;
    bool extend = ev->mods & CIEL_MOD_SHIFT;
    if (ev->mods & CIEL_MOD_CTRL) {
        if (ev->code == CIEL_KEY_LEFT) {
            e->caret = word_left(text, e->caret);
            if (!extend)
                e->anchor = e->caret;
            return true;
        }
        if (ev->code == CIEL_KEY_RIGHT) {
            e->caret = word_right(text, n, e->caret);
            if (!extend)
                e->anchor = e->caret;
            return true;
        }
        if (ev->code == CIEL_KEY_BACKSPACE) {
            if (lo == hi && lo)
                lo = word_left(text, lo);
            return replace(e, text, cap, n, lo, hi, NULL, 0);
        }
        if (ev->code == CIEL_KEY_DELETE) {
            if (lo == hi && hi < n)
                hi = word_right(text, n, hi);
            return replace(e, text, cap, n, lo, hi, NULL, 0);
        }
        switch (ev->ch | 32) {
        case 'a':
            e->anchor = 0;
            e->caret = n;
            return true;
        case 'z':
            return apply_undo(e, text, cap, extend);
        case 'y':
            return apply_undo(e, text, cap, true);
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
        else e->caret = ciel_utf8_prev(text, e->caret);
        break;
    case CIEL_KEY_RIGHT:
        if (!extend && lo != hi) e->caret = hi;
        else e->caret += ciel_utf8_offset(text + e->caret, n - e->caret, 1);
        break;
    case CIEL_KEY_BACKSPACE:
    case CIEL_KEY_DELETE:
        if (lo == hi) {
            if (ev->code == CIEL_KEY_BACKSPACE && lo)
                lo = ciel_utf8_prev(text, lo);
            else if (ev->code == CIEL_KEY_DELETE && hi < n)
                hi += ciel_utf8_offset(text + hi, n - hi, 1);
        }
        return replace(e, text, cap, n, lo, hi, NULL, 0);
    default: {
        if (ev->ch < 32 || (ev->ch >= 127 && ev->ch < 160))
            return false;
        char encoded[4];
        unsigned bytes = ciel_utf8_encode(ev->ch, encoded);
        return bytes && replace(e, text, cap, n, lo, hi, encoded, bytes);
    }
    }
    if (!extend)
        e->anchor = e->caret;
    return true;
}
