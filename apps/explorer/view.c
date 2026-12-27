#include "explorer.h"
#include <ciel/string.h>

enum { INK = 0x101622, EDGE = 0x8fa3c0, PAPER = 0xffffff };

int sidebar_width(int width)
{
    if (width < 400)
        return 0;
    if (width < 630)
        return 128;
    return width > 800 ? 196 : width / 4;
}

int address_end(int width)
{
    return width - (width < 410 ? 12 : TOOLS_W);
}

int column_x(int width, int column, bool simple)
{
    int start = sidebar_width(width), end = width - TRACK;
    int area = end - start;
    int date = !simple && area >= 390 ? 105 : 0;
    int type = !simple && area >= 310 ? (area >= 490 ? 122 : 88) : 0;
    int size = !simple && area >= 230 ? (area >= 490 ? 95 : 76) : 0;
    switch (column) {
    case COL_NAME: return start;
    case COL_SIZE: return end - date - type - size;
    case COL_TYPE: return end - date - type;
    case COL_DATE: return end - date;
    default: return end;
    }
}

static void arrow(ciel_canvas_t *c, int x, int y, bool down)
{
    for (int i = 0; i < 5; i++)
        ciel_canvas_fill(c, x - 4 + i, y + (down ? i : 4 - i), 9 - 2 * i, 1, INK);
}

static void separator(ciel_canvas_t *c, int x, int y, int h)
{
    ciel_canvas_fill(c, x, y, 1, h, EDGE);
    ciel_canvas_fill(c, x + 1, y, 1, h, PAPER);
}

static void toolbar(ciel_canvas_t *c, const browser_t *b, int w)
{
    static const char *const left[] = {"back", "forward", "up", "home"};
    static const char *const right[] = {"refresh", "new_folder", "search"};
    int y = BAR + 11, end = address_end(w);
    ciel_canvas_gradient(c, 0, BAR, w, TOOLBAR, 0xf4f7fd, 0xd4dfef);
    ciel_canvas_fill(c, 0, BAR, w, 1, PAPER);
    ciel_canvas_fill(c, 0, BAR + TOOLBAR - 1, w, 1, EDGE);
    for (int i = 0; i < 4; i++)
        ciel_canvas_icon(c, left[i], 12 + i * BUTTON + (i == 3 ? 10 : 0), y, 16);
    separator(c, 106, y - 4, 24);
    int pw = end - ADDRESS_X;
    if (pw >= 46) {
        ciel_canvas_fill(c, ADDRESS_X, y - 4, pw, 24, PAPER);
        ciel_canvas_frame(c, ADDRESS_X, y - 4, pw, 24, b->editing ? c->theme->accent : EDGE);
        int chars = (pw - 45) / 8;
        int skip = (int)strlen(b->path) - chars;
        const char *display = b->path + (skip > 0 ? skip : 0);
        if (skip > 0 && chars > 3 && !b->editing) {
            ciel_canvas_text(c, ADDRESS_X + 6, y, 24, "...", INK);
            ciel_canvas_text(c, ADDRESS_X + 30, y, (chars - 3) * 8, display + 3, INK);
        } else
            ciel_canvas_text(c, ADDRESS_X + 6, y, chars * 8, display, INK);
        if (b->editing)
            ciel_canvas_fill(c, ADDRESS_X + 6 + (int)strlen(display) * 8, y, 1, 16, INK);
        ciel_canvas_icon(c, "folder", end - 39, y, 16);
        arrow(c, end - 11, y + 6, true);
    }
    if (w < 410)
        return;
    separator(c, end + 10, y - 4, 24);
    for (int i = 0; i < 3; i++)
        ciel_canvas_icon(c, right[i], end + 26 + i * BUTTON, y, 16);
    separator(c, w - 47, y - 4, 24);
    for (int i = 0; i < 3; i++) {
        ciel_canvas_fill(c, w - 32, y + 1 + 6 * i, 3, 3, INK);
        ciel_canvas_fill(c, w - 26, y + 2 + 6 * i, 11, 2, INK);
    }
}

int place_y(const browser_t *b, int index)
{
    int y = LIST_Y + 8 + (index - b->place_scroll) * ROW_H;
    for (int i = b->place_scroll; i < b->place_count && i <= index; i++)
        if (b->places[i].divider)
            y += 16;
    return y;
}

int sidebar_limit(const browser_t *b, int width, int height)
{
    int bottom = height - STATUS_H;
    if (b->tree || b->lines || b->selected >= b->count)
        return bottom;
    int card = sidebar_width(width) * 2 / 3 + 55;
    if (bottom - card >= LIST_Y + 2 * ROW_H + 8 &&
        (bottom - card >= LIST_Y + 8 + b->place_count * ROW_H + 16 || b->pixels))
        return bottom - card;
    return bottom;
}

static void preview_card(ciel_canvas_t *c, const browser_t *b, int side, int top, int bottom)
{
    const entry_t *e = &b->entries[b->selected];
    ciel_canvas_fill(c, 0, top, side, 1, EDGE);
    ciel_canvas_fill(c, 0, top + 1, side, 1, PAPER);
    int w = side - 20, h = bottom - top - 55;
    char size[24] = "";
    if (e->file.type == CIEL_DIRENT_FILE)
        file_size(size, e->file.size);
    if (b->pixels) {
        int iw = w, ih = iw * (int)b->image_h / (int)b->image_w;
        if (ih > h) {
            ih = h;
            iw = ih * (int)b->image_w / (int)b->image_h;
        }
        if (!iw) iw = 1;
        if (!ih) ih = 1;
        int x = (side - iw) / 2, y = top + 9 + (h - ih) / 2;
        ciel_canvas_frame(c, x - 1, y - 1, iw + 2, ih + 2, EDGE);
        ciel_canvas_image(c, x, y, iw, ih, b->pixels, b->image_w, b->image_h);
        char dim[32], n[11];
        ciel_u32(dim, b->image_w);
        ciel_strlcpy(dim + strlen(dim), " x ", 4);
        ciel_u32(n, b->image_h);
        ciel_strlcpy(dim + strlen(dim), n, sizeof(dim) - strlen(dim));
        ciel_canvas_text(c, 10, bottom - 21, w, dim, INK);
        int size_x = side - 10 - 8 * (int)strlen(size);
        if (size_x > 14 + (int)strlen(dim) * 8)
            ciel_canvas_text(c, size_x, bottom - 21, w, size, INK);
    } else {
        ciel_canvas_icon(c, display_icon(e), (side - 48) / 2, top + 9 + (h - 48) / 2, 48);
        ciel_canvas_text(c, 10, bottom - 21, w, *size ? size : e->type, INK);
    }
    ciel_canvas_text(c, 10, bottom - 41, w, display_name(e), INK);
}

static void sidebar(ciel_canvas_t *c, const browser_t *b, int w, int h)
{
    int side = sidebar_width(w), y = BAR + TOOLBAR, bottom = h - STATUS_H;
    if (!side || c->tx >= side || c->ty + c->height <= y)
        return;
    ciel_canvas_gradient(c, 0, y, side, bottom - y, 0xdfe6f1, 0xd3ddec);
    ciel_canvas_fill(c, side - 1, y, 1, bottom - y, EDGE);
    ciel_canvas_fill(c, 0, LIST_Y - 1, side, 1, EDGE);
    for (int i = 0; i < 2; i++) {
        int x = i ? side / 2 : 3, tw = side / 2 - 3;
        bool active = b->tree == (i != 0);
        ciel_canvas_gradient(c, x, y + 2, tw, HEADER - 2, 0xf9fbff, active ? 0xdfe6f1 : 0xc2d0e6);
        ciel_canvas_frame(c, x, y + 2, tw, HEADER - 2, EDGE);
        if (active)
            ciel_canvas_fill(c, x + 1, LIST_Y - 2, tw - 2, 3, 0xdfe6f1);
        ciel_canvas_text(c, x + (tw - (i ? 32 : 48)) / 2, y + 5, tw, i ? "Tree" : "Places", INK);
    }
    int limit = sidebar_limit(b, w, h);
    for (int i = b->place_scroll; i < b->place_count; i++) {
        const place_t *p = &b->places[i];
        int py = place_y(b, i);
        if (py + ROW_H > limit)
            break;
        if (p->divider) {
            ciel_canvas_fill(c, 10, py - 9, side - 20, 1, EDGE);
            ciel_canvas_fill(c, 10, py - 8, side - 20, 1, PAPER);
        }
        if (p->current) {
            ciel_canvas_gradient(c, 7, py, side - 15, ROW_H, 0xe8edf6, 0xc4d1e5);
            ciel_canvas_frame(c, 7, py, side - 15, ROW_H, EDGE);
        }
        int x = 13 + p->indent * 12;
        if (p->indent) {
            ciel_canvas_fill(c, x - 9, py, 1, 12, EDGE);
            ciel_canvas_fill(c, x - 9, py + 11, 7, 1, EDGE);
        }
        ciel_canvas_icon(c, p->icon, x, py + 3, 16);
        char name[CIEL_NAME_MAX];
        ciel_strlcpy(name, p->label, sizeof(name));
        if (!b->tree && name[0] >= 'a' && name[0] <= 'z')
            name[0] -= 'a' - 'A';
        ciel_canvas_text(c, x + 22, py + 3, side - x - 29, name, INK);
    }
    if (limit < bottom && c->ty + c->height > limit)
        preview_card(c, b, side - 1, limit, bottom);
}

static void draw_header(ciel_canvas_t *c, const browser_t *b, int *col)
{
    static const char *const titles[] = {"Name", "Size", "Type", "Modified"};
    int y = LIST_Y - HEADER;
    for (int i = 0; i < COL_END; i++) {
        int x = col[i], w = col[i + 1] - x;
        if (!w)
            continue;
        ciel_canvas_gradient(c, x, y, w, HEADER, 0xf2f6fc, 0xcdd9eb);
        ciel_canvas_fill(c, x, y, 1, HEADER, PAPER);
        ciel_canvas_fill(c, x + w - 1, y, 1, HEADER, EDGE);
        ciel_canvas_fill(c, x, LIST_Y - 1, w, 1, EDGE);
        ciel_canvas_text(c, i == COL_SIZE ? x + w - 44 : x + 9, y + 4,
                         w - 10, b->lines ? "Preview" : titles[i], INK);
        if (b->sort == i && !b->lines)
            arrow(c, i == COL_SIZE ? x + 12 : x + w - 12, y + 9, b->descending);
    }
}

static void draw_row(ciel_canvas_t *c, const browser_t *b, unsigned i, int y, int *col)
{
    if (c->ty + c->height <= y || c->ty >= y + ROW_H)
        return;
    int start = col[0], width = col[COL_END] - start;
    if (b->lines) {
        ciel_canvas_text(c, start + 10, y + 3, width - 18, b->lines[i], INK);
        return;
    }
    const entry_t *e = &b->entries[i];
    bool active = b->selected == i;
    uint32_t ink = active ? PAPER : INK;
    if (active)
        ciel_canvas_gradient(c, start + 6, y, width - 7, ROW_H, 0x3061b6, 0x204d9b);
    if (c->tx < col[COL_SIZE] && c->tx + c->width > start) {
        ciel_canvas_icon(c, display_icon(e), start + 10, y + 3, 16);
        ciel_canvas_text(c, start + 32, y + 3, col[COL_SIZE] - start - 37,
                         display_name(e), ink);
    }
    if (e->file.type == CIEL_DIRENT_FILE && col[COL_SIZE] < col[COL_TYPE]) {
        char size[24];
        file_size(size, e->file.size);
        int x = col[COL_TYPE] - 9 - 8 * (int)strlen(size);
        ciel_canvas_text(c, x, y + 3, col[COL_TYPE] - x, size, ink);
    }
    ciel_canvas_text(c, col[COL_TYPE] + 9, y + 3, col[COL_DATE] - col[COL_TYPE] - 10, e->type, ink);
    if (col[COL_DATE] < col[COL_END]) {
        char date[11] = "-";
        if (e->date) {
            char digits[11];
            ciel_u32(digits, e->date);
            memcpy(date, digits, 4);
            date[4] = date[7] = '-';
            memcpy(date + 5, digits + 4, 2);
            memcpy(date + 8, digits + 6, 3);
        }
        ciel_canvas_text(c, col[COL_DATE] + 9, y + 3, 84, date, ink);
    }
}

static void scrollbar(ciel_canvas_t *c, const browser_t *b, int w, int h)
{
    int x = w - TRACK, top = LIST_Y - HEADER, bottom = h - STATUS_H;
    if (c->tx + c->width <= x)
        return;
    ciel_canvas_fill(c, x, top, TRACK, bottom - top, 0xf0f4fa);
    ciel_canvas_frame(c, x, top, TRACK, bottom - top, EDGE);
    ciel_canvas_button(c, x, top, TRACK, TRACK, "", false);
    ciel_canvas_button(c, x, bottom - TRACK, TRACK, TRACK, "", false);
    arrow(c, x + 8, top + 6, false);
    arrow(c, x + 8, bottom - 11, true);
    int rows = (bottom - LIST_Y) / ROW_H;
    if ((int)b->count > rows && rows > 0) {
        int track = bottom - top - 2 * TRACK;
        int thumb = track * rows / (int)b->count;
        if (thumb < 12)
            thumb = 12;
        int offset = (track - thumb) * (int)b->scroll / ((int)b->count - rows);
        ciel_canvas_button(c, x, top + TRACK + offset, TRACK, thumb, "", false);
    }
}

static void status(ciel_canvas_t *c, const browser_t *b, int w, int h)
{
    int y = h - STATUS_H;
    ciel_canvas_gradient(c, 0, y, w, STATUS_H, 0xe8eef8, 0xd2deee);
    ciel_canvas_fill(c, 0, y, w, 1, EDGE);
    ciel_canvas_fill(c, 0, y + 1, w, 1, PAPER);
    if (b->lines)
        return;
    char text[32];
    if (b->page || b->more) {
        ciel_strlcpy(text, "Page ", sizeof(text));
        ciel_u32(text + 5, b->page + 1);
        if (b->more)
            ciel_strlcpy(text + strlen(text), "+", 2);
    } else {
        ciel_u32(text, b->count);
        ciel_strlcpy(text + strlen(text), b->count == 1 ? " item" : " items", 8);
    }
    ciel_canvas_text(c, 10, y + 5, 90, text, INK);
    separator(c, 96, y + 4, 17);
    if (b->selected < b->count) {
        const ciel_dirent_t *e = &b->entries[b->selected].file;
        ciel_canvas_text(c, 114, y + 5, 93, "1 selected", INK);
        if (e->type == CIEL_DIRENT_FILE) {
            file_size(text, e->size);
            ciel_canvas_text(c, 210, y + 5, 100, text, INK);
        }
    }
    if (*b->filter) {
        ciel_canvas_text(c, 305, y + 5, 64, "Filter:", INK);
        ciel_canvas_text(c, 369, y + 5, w - 385, b->filter, INK);
    }
}

void paint_browser(ciel_canvas_t *c, const browser_t *b)
{
    int w = c->surface_width, h = c->surface_height;
    if (c->ty < BAR + TOOLBAR)
        toolbar(c, b, w);
    int col[COL_END + 1];
    for (int i = 0; i <= COL_END; i++)
        col[i] = column_x(w, i, b->simple || b->lines);
    sidebar(c, b, w, h);
    if (c->tx + c->width > col[0]) {
        ciel_canvas_fill(c, col[0], LIST_Y, w - col[0], h - LIST_Y - STATUS_H, PAPER);
        if (c->ty < LIST_Y)
            draw_header(c, b, col);
        int y = LIST_Y;
        for (unsigned i = b->scroll; i < b->count && y + ROW_H <= h - STATUS_H; i++, y += ROW_H)
            draw_row(c, b, i, y, col);
        if (!b->count)
            ciel_canvas_text(c, col[0] + 12, LIST_Y + 12, w - col[0] - 36,
                             *b->filter ? "No matching items" : "This folder is empty", c->theme->muted);
        scrollbar(c, b, w, h);
    }
    if (c->ty + c->height > h - STATUS_H)
        status(c, b, w, h);
}
