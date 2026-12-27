#include <ciel/chooser.h>
#include <ciel/string.h>

enum { WIDTH = 344, HEIGHT = 206, ROW = 34, TOP = 34, BUTTONS = 166 };

static int load(ciel_chooser_t *c, unsigned first)
{
    unsigned rows = sizeof(c->items) / sizeof(c->items[0]);
    c->first = first;
    c->count = c->selected = 0;
    c->more = false;
    for (unsigned i = 0; i <= rows; i++) {
        ciel_handler_t item;
        int result = ciel_handler(c->kind, c->key, first + i, &item);
        if (result < 0)
            return result;
        if (!result)
            break;
        if (i == rows)
            c->more = true;
        else
            c->items[c->count++] = item;
    }
    return c->count ? 0 : CIEL_APP_UNSUPPORTED;
}

int ciel_chooser_begin(ciel_chooser_t *c, unsigned kind, const char *key)
{
    c->kind = kind;
    if (ciel_strlcpy(c->key, key, sizeof(c->key)) >= sizeof(c->key))
        return CIEL_APP_INVALID;
    int result = load(c, 0);
    if (result == CIEL_APP_UNSUPPORTED && kind == CIEL_DOCUMENT) {
        c->kind = CIEL_OTHER_APPS;
        return load(c, 0);
    }
    return result;
}

void ciel_chooser_paint(const ciel_chooser_t *c, ciel_widget_view_t *view, ciel_canvas_t *canvas)
{
    const ciel_gui_theme_t *t = &view->theme;
    int x = ((int)view->width - WIDTH) / 2, y = ((int)view->height - HEIGHT) / 2;
    bool other = c->kind == CIEL_OTHER_APPS;
    bool open = c->kind == CIEL_DOCUMENT || other;
    ciel_canvas_fill(canvas, x + 3, y + 3, WIDTH, HEIGHT, t->border);
    ciel_canvas_fill(canvas, x, y, WIDTH, HEIGHT, t->background);
    ciel_canvas_frame(canvas, x, y, WIDTH, HEIGHT, t->border);
    ciel_canvas_gradient(canvas, x + 1, y + 1, WIDTH - 2, 27, t->accent, t->selection);
    ciel_canvas_text(canvas, x + 10, y + 7, WIDTH - 100,
                     open ? "Open with..." : "Choose default", t->accent_text);
    if (c->first)
        ciel_canvas_button(canvas, x + WIDTH - 72, y + 3, 30, 22, "<", false);
    if (c->more)
        ciel_canvas_button(canvas, x + WIDTH - 38, y + 3, 30, 22, ">", false);
    for (unsigned i = 0; i < c->count; i++) {
        const ciel_app_info_t *app = &c->items[i].app;
        int row = y + TOP + i * ROW;
        bool active = i == c->selected;
        ciel_canvas_fill(canvas, x + 8, row, WIDTH - 16, ROW, active ? t->selection : t->panel_light);
        ciel_canvas_icon(canvas, app->icon, x + 14, row + 5, 24);
        ciel_canvas_text(canvas, x + 46, row + 1, WIDTH - 60, app->name,
                         active ? t->accent_text : t->foreground);
        ciel_canvas_text(canvas, x + 46, row + 17, WIDTH - 60, app->id,
                         active ? t->accent_text : t->muted);
    }
    const ciel_handler_t *item = &c->items[c->selected];
    if (other)
        ciel_canvas_text(canvas, x + 10, y + 143, WIDTH - 20, "All apps - compatibility not checked", t->muted);
    else {
        ciel_canvas_text(canvas, x + 10, y + 143, 100, item->kind == CIEL_EXTENSION ?
                         "Extension:" : item->kind == CIEL_MIME ? "MIME type:" : "Role:", t->muted);
        ciel_canvas_text(canvas, x + 108, y + 143, open ? 108 : WIDTH - 120, item->key, t->foreground);
        if (open)
            ciel_canvas_button(canvas, x + 224, y + 139, 110, 24, "Other apps", false);
    }
    if (open)
        ciel_canvas_button(canvas, x + 10, y + BUTTONS, 102, 30, "Open once", true);
    if (!other)
        ciel_canvas_button(canvas, x + 118, y + BUTTONS, 118, 30, open ? "Always use" : "Set default", !open);
    ciel_canvas_button(canvas, x + 242, y + BUTTONS, 92, 30, "Cancel", false);
}

int ciel_chooser_event(ciel_chooser_t *c, ciel_widget_view_t *view, const ciel_gui_event_t *e)
{
    bool other = c->kind == CIEL_OTHER_APPS;
    bool open = c->kind == CIEL_DOCUMENT || other;
    bool prev = false, next = false;
    if (e->type == CIEL_GUI_KEY) {
        if (e->code == CIEL_KEY_ESCAPE)
            return CIEL_CANCEL;
        if (e->code == CIEL_KEY_ENTER)
            return other || (open && !(e->mods & CIEL_MOD_CTRL)) ? CIEL_ONCE : CIEL_REMEMBER;
        if (e->code == CIEL_KEY_UP && c->selected)
            c->selected--;
        else if (e->code == CIEL_KEY_DOWN && c->selected + 1 < c->count)
            c->selected++;
        else {
            prev = e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_UP;
            next = e->code == CIEL_KEY_RIGHT || e->code == CIEL_KEY_DOWN;
        }
    } else if (e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT)) {
        int x = e->x - ((int)view->width - WIDTH) / 2;
        int y = e->y - ((int)view->height - HEIGHT) / 2;
        if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT)
            return CIEL_CANCEL;
        if (y >= TOP && y < TOP + (int)c->count * ROW)
            c->selected = (y - TOP) / ROW;
        if (open && !other && y >= 139 && y < 163 && x >= 224 && x < 334) {
            c->kind = CIEL_OTHER_APPS;
            view->dirty = true;
            return load(c, 0);
        }
        if (y >= BUTTONS && y < BUTTONS + 30) {
            if (open && x >= 10 && x < 112)
                return CIEL_ONCE;
            if (!other && x >= 118 && x < 236)
                return CIEL_REMEMBER;
            if (x >= 242 && x < 334)
                return CIEL_CANCEL;
        }
        prev = y < 28 && x >= WIDTH - 72 && x < WIDTH - 42;
        next = y < 28 && x >= WIDTH - 38;
    } else
        return CIEL_CHOOSING;
    view->dirty = true;
    if (next && c->more)
        return load(c, c->first + c->count);
    if (prev && c->first) {
        int error = load(c, c->first - sizeof(c->items) / sizeof(c->items[0]));
        if (!error)
            c->selected = c->count - 1;
        return error;
    }
    return CIEL_CHOOSING;
}
