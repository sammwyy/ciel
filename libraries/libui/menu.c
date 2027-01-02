#include "menu.h"
#include <ciel/string.h>

enum { BAR = CIEL_MENU_HEIGHT, ROW = 23, PAD = 3 };

void ciel_widget_popup(ciel_widget_view_t *v, int x, int y,
                       const ciel_popup_item_t *items, unsigned count)
{
    v->popup.count = 0;
    v->dirty = true;
    if (!count || count > 32 || !items)
        return;
    int w = 154, top = v->menu.menus ? BAR : 0;
    for (unsigned i = 0; i < count; i++) {
        int width = 44 + (int)font_measure(font_ui(), items[i].label, 128);
        if (width > w)
            w = width;
    }
    if (w > (int)v->width)
        w = v->width;
    int rows = ((int)v->height - top - 4) / ROW;
    if (rows < 1)
        return;
    int h = ROW * (rows < (int)count ? rows : (int)count) + 4;
    if (x + w > (int)v->width)
        x = (int)v->width - w;
    if (y + h > (int)v->height)
        y = (int)v->height - h;
    v->popup = (ciel_popup_t){items, {x < 0 ? 0 : x, y < top ? top : y, w, h}, count, -1, 0};
}

void paint_popup(ciel_canvas_t *c, const ciel_popup_t *m)
{
    ciel_box_t b = m->box;
    if (!m->count || c->ty >= b.y + b.height || c->ty + c->height <= b.y)
        return;
    ciel_canvas_fill(c, b.x, b.y, b.width, b.height, c->theme->panel_light);
    ciel_canvas_frame(c, b.x, b.y, b.width, b.height, c->theme->border);
    for (int i = m->first; i < m->first + (b.height - 4) / ROW; i++) {
        int y = b.y + 2 + (i - m->first) * ROW;
        if (i == m->hot)
            ciel_canvas_fill(c, b.x + 2, y, b.width - 4, ROW, c->theme->selection);
        y += (ROW - 16) / 2;
        if (m->items[i].icon)
            ciel_canvas_icon(c, m->items[i].icon, b.x + 8, y, 16);
        ciel_canvas_text(c, b.x + 34, y, b.width - 38, m->items[i].label,
                         i == m->hot ? c->theme->accent_text : c->theme->foreground);
    }
}

bool popup_event(ciel_widget_view_t *v, const ciel_gui_event_t *e, unsigned *action)
{
    *action = 0;
    ciel_popup_t *m = &v->popup;
    ciel_box_t b = m->box;
    int rows = (b.height - 4) / ROW;
    int y = e->y - b.y - 2;
    int row = e->x >= b.x && e->x < b.x + b.width && y >= 0 && y < b.height - 4 ?
              m->first + y / ROW : -1;
    bool key = e->type == CIEL_GUI_KEY;
    if (e->type == CIEL_GUI_MOUSE && e->ch) {
        if ((int32_t)e->ch > 0 && m->first)
            m->first--;
        else if ((int32_t)e->ch < 0 && m->first + rows < m->count)
            m->first++;
        m->hot = -1;
        ciel_widget_invalidate(v, b.x, b.y, b.width, b.height);
        return true;
    }
    if (e->type == CIEL_GUI_HOVER || (key && (e->code == CIEL_KEY_DOWN || e->code == CIEL_KEY_UP))) {
        if (key)
            row = e->code == CIEL_KEY_DOWN ? (m->hot + 1) % m->count :
                  m->hot <= 0 ? m->count - 1 : m->hot - 1;
        if (m->hot != row) {
            m->hot = row;
            if (row >= 0 && row < m->first)
                m->first = row;
            if (row >= m->first + rows)
                m->first = row + 1 - rows;
            ciel_widget_invalidate(v, b.x, b.y, b.width, b.height);
        }
        return true;
    }
    if (key)
        row = e->code == CIEL_KEY_ENTER ? m->hot : -1;
    else if (e->type == CIEL_GUI_BLUR || e->type == CIEL_GUI_RESIZE)
        row = -1;
    else if (e->type != CIEL_GUI_MOUSE || !e->code)
        return e->type == CIEL_GUI_MOUSE;
    else if (!(e->code & CIEL_GUI_MOUSE_LEFT))
        row = -1;
    m->count = 0;
    v->dirty = true;
    if (row >= 0)
        *action = m->items[row].action;
    return true;
}

bool ciel_input_popup(ciel_widget_view_t *v, const ciel_gui_event_t *e, ciel_box_t box,
                      ciel_input_edit_t *edit, char *text, unsigned capacity)
{
    static const ciel_popup_item_t items[] = {
        {"Undo         Ctrl+Z", "undo", 'z'},
        {"Cut          Ctrl+X", "cut", 'x'}, {"Copy         Ctrl+C", "copy", 'c'},
        {"Paste        Ctrl+V", "paste", 'v'}, {"Select all   Ctrl+A", "editor", 'a'}
    };
    if (!v->popup.count) {
        if (e->type != CIEL_GUI_MOUSE || !(e->code & CIEL_GUI_MOUSE_RIGHT) ||
            e->x < box.x || e->x >= box.x + box.width || e->y < box.y || e->y >= box.y + box.height)
            return false;
        edit->dragging = false;
        ciel_widget_popup(v, e->x, e->y, items, sizeof(items) / sizeof(items[0]));
        return true;
    }
    unsigned action;
    if (v->popup.items != items || !popup_event(v, e, &action))
        return false;
    if (action) {
        ciel_gui_event_t key = {.type = CIEL_GUI_KEY, .mods = CIEL_MOD_CTRL, .ch = action};
        ciel_input_event(edit, box, text, capacity, &key);
    }
    return true;
}

static int title_x(const ciel_menubar_t *bar, int index)
{
    int x = 3;
    for (int i = 0; i < index; i++)
        x += (int)font_measure(font_ui(), bar->menus[i].label, 64) + 18;
    return x;
}

static int popup_height(const ciel_menubar_t *bar)
{
    return bar->open < 0 ? 0 : 2 * PAD + ROW * bar->menus[bar->open].count;
}

static void popup_bounds(const ciel_widget_view_t *v, int *x, int *w)
{
    const ciel_menu_t *m = &v->menu.menus[v->menu.open];
    *w = 140;
    for (unsigned i = 0; i < m->count; i++) {
        int width = (int)font_measure(font_ui(), m->items[i].label, 128) + 40;
        if (width > *w)
            *w = width;
    }
    if (*w > (int)v->width - 2)
        *w = (int)v->width - 2;
    *x = title_x(&v->menu, v->menu.open);
    if (*x + *w > (int)v->width - 2)
        *x = (int)v->width - 2 - *w;
}

static void paint_menu(ciel_widget_view_t *v, ciel_canvas_t *c)
{
    const ciel_menubar_t *b = &v->menu;
    const ciel_gui_theme_t *t = c->theme;
    if (c->ty < BAR) {
        ciel_canvas_gradient(c, 0, 0, v->width, BAR, t->background, t->panel);
        ciel_canvas_fill(c, 0, BAR - 1, v->width, 1, t->border);
        for (int i = 0; i < b->count; i++) {
            int x = title_x(b, i), w = title_x(b, i + 1) - x;
            if (i == b->open || i == b->hot) {
                ciel_canvas_selection(c, (ciel_box_t){x, 1, w, BAR - 2});
                ciel_canvas_frame(c, x, 1, w, BAR - 2, t->accent);
            }
            ciel_canvas_text(c, x + 9, 4, w - 16, b->menus[i].label,
                             i == b->open || i == b->hot ? t->accent_text : t->foreground);
        }
    }
    if (b->open < 0 || c->ty >= BAR + popup_height(b) + 2)
        return;
    int x, w, h = popup_height(b);
    popup_bounds(v, &x, &w);
    ciel_canvas_fill(c, x + 2, BAR + 2, w, h, t->border);
    ciel_canvas_fill(c, x, BAR, w, h, t->panel_light);
    ciel_canvas_frame(c, x, BAR, w, h, t->border);
    const ciel_menu_t *m = &b->menus[b->open];
    for (int i = 0; i < (int)m->count; i++) {
        int y = BAR + PAD + ROW * i;
        const ciel_menu_item_t *entry = &m->items[i];
        bool hot = !entry->disabled && b->item == i;
        uint32_t ink = entry->disabled ? t->border : hot ? t->accent_text : t->foreground;
        if (hot)
            ciel_canvas_selection(c, (ciel_box_t){x + PAD, y, w - 2 * PAD, ROW});
        if (entry->checked)
            ciel_canvas_fill(c, x + 10, y + 9, 5, 5, ink);
        ciel_canvas_text(c, x + 24, y + 4, w - 30, entry->label, ink);
    }
}

int ciel_widget_menus(ciel_widget_view_t *v, const ciel_menu_t *menus, unsigned count)
{
    if (v && !menus && !count) {
        v->menu = (ciel_menubar_t){.hot = -1, .open = -1, .item = -1};
        v->dirty = true;
        return ciel_gui_hover(v->handle, v->count > 1 ? CIEL_GUI_SURFACE_MAX_HEIGHT : 0);
    }
    if (!v || !menus || !count)
        return -1;
    unsigned height = 0;
    for (unsigned i = 0; i < count; i++) {
        if (!menus[i].items || !menus[i].count || menus[i].count > 32)
            return -1;
        if (menus[i].count > height)
            height = menus[i].count;
    }
    if (ciel_gui_hover(v->handle, v->count > 1 ? CIEL_GUI_SURFACE_MAX_HEIGHT :
                       BAR + 2 * PAD + height * ROW))
        return -1;
    v->menu = (ciel_menubar_t){menus, (int)count, -1, -1, -1, paint_menu};
    v->dirty = true;
    return 0;
}

static void step(ciel_menubar_t *b, int delta)
{
    const ciel_menu_t *m = &b->menus[b->open];
    int n = (int)m->count;
    if (b->item < 0 && delta < 0)
        b->item = 0;
    for (int i = 0; i < n; i++) {
        b->item = (b->item + n + delta) % n;
        if (!m->items[b->item].disabled)
            return;
    }
    b->item = -1;
}

static void activate(ciel_widget_view_t *v)
{
    ciel_menubar_t *b = &v->menu;
    if (b->item < 0)
        return;
    const ciel_menu_item_t *entry = &b->menus[b->open].items[b->item];
    if (entry->disabled)
        return;
    b->open = b->item = b->hot = -1;
    v->dirty = true;
    if (v->on_action) {
        ciel_widget_flush(v);
        v->on_action(v, entry->action, v->context);
    }
}

bool menu_event(ciel_widget_view_t *v, const ciel_gui_event_t *e)
{
    ciel_menubar_t *b = &v->menu;
    int open = b->open, hot = b->hot, item = b->item;
    int height = popup_height(b);
    int old_x = 0, old_w = 0;
    if (open >= 0)
        popup_bounds(v, &old_x, &old_w);
    if (e->type == CIEL_GUI_BLUR) {
        b->hot = b->open = b->item = -1;
    } else if (e->type == CIEL_GUI_KEY) {
        if (open < 0 && e->code != CIEL_KEY_F10)
            return false;
        b->hot = -1;
        if (e->code == CIEL_KEY_ESCAPE || e->code == CIEL_KEY_F10) {
            b->open = open < 0 ? 0 : -1;
            b->item = -1;
            if (b->open >= 0)
                step(b, 1);
        } else if (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT) {
            b->open = (open + b->count + (e->code == CIEL_KEY_LEFT ? -1 : 1)) % b->count;
            b->item = -1;
            step(b, 1);
        } else if (e->code == CIEL_KEY_UP || e->code == CIEL_KEY_DOWN)
            step(b, e->code == CIEL_KEY_DOWN ? 1 : -1);
        else if (e->code == CIEL_KEY_ENTER)
            activate(v);
    } else if (e->type == CIEL_GUI_HOVER || (e->type == CIEL_GUI_MOUSE && e->code)) {
        bool click = e->type == CIEL_GUI_MOUSE;
        int title = -1;
        if (e->y >= 0 && e->y < BAR && e->x >= 3)
            for (int i = 0; i < b->count; i++)
                if (e->x < title_x(b, i + 1)) {
                    title = i;
                    break;
                }
        b->hot = title;
        b->item = -1;
        if (title >= 0) {
            if (click || open >= 0)
                b->open = click && title == open ? -1 : title;
        } else if (open >= 0) {
            int x, w, dy = e->y - BAR - PAD;
            popup_bounds(v, &x, &w);
            if (e->x >= x && e->x < x + w && dy >= 0 && dy < height - 2 * PAD) {
                b->item = dy / ROW;
                if (click && (e->code & CIEL_GUI_MOUSE_LEFT))
                    activate(v);
            } else if (click)
                b->open = -1;
        } else if (click && e->y >= BAR)
            return false;
    } else
        return false;
    if (open != b->open || item != b->item || hot != b->hot) {
        if (open != b->open || hot != b->hot) {
            int indices[] = {open, hot, b->open, b->hot};
            for (int i = 0; i < 4; i++) {
                int id = indices[i];
                if (id < 0)
                    continue;
                int x = title_x(b, id);
                ciel_widget_invalidate(v, x, 0, title_x(b, id + 1) - x, BAR);
            }
        }
        if (open != b->open) {
            if (open >= 0)
                ciel_widget_invalidate(v, old_x, BAR, old_w + 2, height + 2);
            if (b->open >= 0) {
                int x, w;
                popup_bounds(v, &x, &w);
                ciel_widget_invalidate(v, x, BAR, w + 2, popup_height(b) + 2);
            }
        } else if (open >= 0) {
            if (item >= 0)
                ciel_widget_invalidate(v, old_x, BAR + PAD + ROW * item, old_w, ROW);
            if (b->item >= 0)
                ciel_widget_invalidate(v, old_x, BAR + PAD + ROW * b->item, old_w, ROW);
        }
    }
    if (e->type == CIEL_GUI_HOVER && open < 0 && b->open < 0 && v->count > 1)
        return false;
    return true;
}
