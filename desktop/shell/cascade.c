#include "cascade.h"
#include <arch/platform.h>
#include <ciel/lib/string.h>

enum { ROW = 24, SCROLL = 14, PAD = 4 };

static int height(const menu_item_t *item)
{
    return !item->label ? 9 : item->badge ? 31 : ROW;
}

int cascade_height(const menu_item_t *items, int count)
{
    int h = PAD * 2;
    for (int i = 0; i < count; i++)
        h += height(items + i);
    return h;
}

static void panel(menu_panel_t *p, menu_item_t *items, int count, int width, int x, int y)
{
    rect_t space = wm_workspace();
    int h = cascade_height(items, count);
    for (int i = 0; i < count; i++)
        if (items[i].label)
            width = MAX(width, 54 + gfx_text_width(items[i].label));
    width = MIN(width, MIN(292, space.w / 3));
    if (x + width > space.w)
        x = MAX(0, x - width);
    *p = (menu_panel_t){ .items = items, .count = count, .hot = -1, .limit = count };
    if (h > space.h) {
        p->limit = (space.h - 2 * (PAD + SCROLL)) / ROW;
        h = p->limit * ROW + 2 * (PAD + SCROLL);
    }
    p->frame = rect_make(x, CLAMP(y, 0, space.h - h), width, h);
}

void cascade_open(cascade_t *menu, menu_item_t *items, int count, int x, int bottom,
                  void (*activate)(const menu_item_t *))
{
    *menu = (cascade_t){ .depth = 1, .activate = activate };
    panel(menu->panels, items, count, 216, x, bottom - cascade_height(items, count));
}

rect_t cascade_bounds(const cascade_t *menu)
{
    rect_t r = menu->panels[0].frame;
    for (int i = 1; i < menu->depth; i++) {
        rect_t b = menu->panels[i].frame;
        int right = MAX(r.x + r.w, b.x + b.w), bottom = MAX(r.y + r.h, b.y + b.h);
        r.x = MIN(r.x, b.x);
        r.y = MIN(r.y, b.y);
        r.w = right - r.x;
        r.h = bottom - r.y;
    }
    return r;
}

static rect_t row(const menu_panel_t *p, int i)
{
    int y = p->frame.y + PAD + (p->count > p->limit ? SCROLL : 0);
    for (int n = p->first; n < i; n++)
        y += height(p->items + n);
    return rect_make(p->frame.x + PAD, y, p->frame.w - PAD * 2, height(p->items + i));
}

static void draw_item(const menu_item_t *item, rect_t r, bool hot)
{
    int y = r.y + r.h / 2;
    if (!item->label) {
        gfx_hline(r.x + 4, y, r.w - 8, COLOR_BORDER);
        gfx_hline(r.x + 4, y + 1, r.w - 8, COLOR_PANEL_LIGHT);
        return;
    }
    if (hot) {
        gfx_gradient_v(r.x, r.y, r.w, r.h, COLOR_SELECTION, COLOR_ACCENT_DARK);
        gfx_rect(r.x, r.y, r.w, r.h, desktop_colors->frame);
    }
    color_t ink = hot ? COLOR_ACCENT_TEXT : !item->action && !item->count ? COLOR_TEXT_DIM : COLOR_TEXT;
    if (item->icon && !widget_icon_name(r.x + 9, y - 8, 16, item->icon))
        widget_icon(r.x + 9, y - 8, 16, ICON_APP);
    int max_w = r.w - (item->badge ? 64 : item->count ? 52 : 38);
    size_t len = strlen(item->label);
    if (gfx_text_width_n(item->label, len) <= max_w) {
        gfx_text_n(r.x + 34, y - 8, item->label, len, ink);
    } else {
        int ell_w = gfx_text_width("...");
        size_t chars = 0;
        while (chars < len && gfx_text_width_n(item->label, chars + 1) + ell_w <= max_w)
            chars++;
        gfx_text_n(r.x + 34, y - 8, item->label, chars, ink);
        gfx_text(r.x + 34 + gfx_text_width_n(item->label, chars), y - 8, "...", ink);
    }
    if (item->badge)
        widget_icon_name(r.x + r.w - 28, y - 11, 22, hot ? "ciel_white" : item->badge);
    if (item->count)
        for (int j = 0; j < 5; j++)
            gfx_vline(r.x + r.w - 12 + j, y - 4 + j, 9 - 2 * j, ink);
}

void cascade_draw(const cascade_t *menu)
{
    for (int d = 0; d < menu->depth; d++) {
        const menu_panel_t *p = menu->panels + d;
        rect_t r = p->frame;
        widget_panel(r, COLOR_PANEL, desktop_colors->frame);
        gfx_gradient_v(r.x + 2, r.y + 2, r.w - 4, r.h - 4, COLOR_WINDOW_BG, COLOR_PANEL);
        for (int i = p->first; i < p->first + p->limit; i++)
            draw_item(p->items + i, row(p, i), i == p->hot);
        if (p->count > p->limit)
            for (int i = 0; i < 5; i++) {
                if (p->first)
                    gfx_hline(r.x + r.w / 2 - i, r.y + 7 + i, 1 + 2 * i, COLOR_TEXT);
                if (p->first + p->limit < p->count)
                    gfx_hline(r.x + r.w / 2 - i, r.y + r.h - 7 - i, 1 + 2 * i, COLOR_TEXT);
            }
    }
}

static bool selectable(const menu_item_t *item)
{
    return item->count || item->action;
}

static void move(menu_panel_t *p, int delta)
{
    int i = p->hot < 0 && delta < 0 ? 0 : p->hot;
    for (int n = 0; n < p->count; n++) {
        i = (i + delta + p->count) % p->count;
        if (selectable(p->items + i)) {
            p->hot = i;
            p->first = CLAMP(p->first, MAX(0, i - p->limit + 1), i);
            return;
        }
    }
}

static void expand(cascade_t *m, bool keyboard)
{
    menu_panel_t *p = m->panels + m->depth - 1;
    if (p->hot < 0 || m->depth == ARRAY_SIZE(m->panels))
        return;
    menu_item_t *parent = p->items + p->hot;
    if (!parent->count)
        return;
    menu_panel_t *child = m->panels + m->depth++;
    panel(child, parent->children, parent->count, 180, p->frame.x + p->frame.w - 1,
          row(p, p->hot).y - PAD);
    if (child->frame.x < p->frame.x + p->frame.w - 1)
        child->frame.x = MAX(0, p->frame.x - child->frame.w + 1);
    if (keyboard)
        move(child, 1);
}

bool cascade_tick(cascade_t *m)
{
    if (!m->deadline || timer_ticks() < m->deadline)
        return false;
    m->deadline = 0;
    expand(m, false);
    return true;
}

void cascade_key(cascade_t *m, int code)
{
    m->deadline = 0;
    menu_panel_t *p = m->panels + m->depth - 1;
    switch (code) {
    case KEY_LEFT:
        if (m->depth > 1)
            m->depth--;
        break;
    case KEY_HOME: case KEY_END:
        p->hot = -1;
        move(p, code == KEY_HOME ? 1 : -1);
        break;
    case KEY_UP: case KEY_DOWN:
        move(p, code == KEY_DOWN ? 1 : -1);
        break;
    case KEY_RIGHT: case KEY_ENTER:
        if (p->hot < 0)
            move(p, 1);
        else if (code == KEY_ENTER && p->items[p->hot].action)
            m->activate(p->items + p->hot);
        else
            expand(m, true);
        break;
    }
}

bool cascade_mouse(cascade_t *m, const mouse_event_t *ev)
{
    for (int d = m->depth - 1; d >= 0; d--) {
        menu_panel_t *p = m->panels + d;
        if (!rect_contains(p->frame, ev->x, ev->y))
            continue;
        bool click = (ev->pressed & MOUSE_LEFT) != 0;
        bool rclick = (ev->pressed & MOUSE_RIGHT) != 0;
        int scroll = -ev->wheel;
        if (click && p->count > p->limit) {
            if (ev->y < row(p, p->first).y)
                scroll = -1;
            else if (ev->y >= p->frame.y + p->frame.h - PAD - SCROLL)
                scroll = 1;
        }
        if (scroll && p->count > p->limit) {
            p->first = CLAMP(p->first + scroll, 0, p->count - p->limit);
            p->hot = -1;
            m->depth = d + 1;
            m->deadline = 0;
            return true;
        }
        for (int i = p->first; i < p->first + p->limit; i++) {
            if (!rect_contains(row(p, i), ev->x, ev->y) || !selectable(p->items + i))
                continue;
            if (rclick && m->context && p->items[i].action) {
                p->hot = i;
                m->context(p->items + i, ev->x, ev->y);
                return true;
            }
            if (p->hot == i && !click)
                break;
            p->hot = i;
            m->depth = d + 1;
            m->deadline = 0;
            if (click && p->items[i].action)
                m->activate(p->items + i);
            else if (click)
                expand(m, false);
            else if (p->items[i].count)
                m->deadline = timer_ticks() + 200;
            break;
        }
        return true;
    }
    m->deadline = 0;
    return false;
}
