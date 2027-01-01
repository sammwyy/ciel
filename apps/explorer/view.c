#include "explorer.h"
#include <ciel/file_icons.h>
#include <ciel/string.h>
#include <ciel/text.h>

ciel_split_layout_t browser_split(int width, int height)
{
    int y = BAR + TOOLBAR;
    int initial = width < 630 ? 128 : width > 800 ? 196 : width / 4;
    return (ciel_split_layout_t){{0, y, width, height - STATUS_H - y}, initial, 128, 272, false};
}

int sidebar_width(const browser_t *b, int width)
{
    return ciel_split_extent(&b->split, browser_split(width, 0));
}

int address_end(int width)
{
    return width - (width < 410 ? 12 : TOOLS_W);
}

ciel_box_t address_box(int width)
{
    return (ciel_box_t){ADDRESS_X, BAR + 7, address_end(width) - ADDRESS_X - 41, 24};
}

typedef struct {
    unsigned start, end;
    int x, w;
} crumb_t;

static unsigned layout_crumbs(const char *path, int max_w, crumb_t out[16])
{
    unsigned n = 0;
    size_t len = strlen(path);
    if (!len || path[0] != '/')
        return 0;
    out[n++] = (crumb_t){0, 1, 0, (int)font_measure(font_ui(), "/", 2) + 8};
    unsigned pos = 1;
    while (pos < len && n < 16) {
        unsigned s = pos;
        while (pos < len && path[pos] != '/')
            pos++;
        if (pos > s) {
            int tw = (int)font_measure(font_ui(), path + s, pos - s);
            if (tw > 120)
                tw = 120;
            out[n++] = (crumb_t){s, pos, 0, tw + 8};
        }
        if (pos < len && path[pos] == '/')
            pos++;
    }
    int sep_w = 12;
    unsigned first = 0;
    for (;;) {
        int total = 0;
        for (unsigned i = first; i < n; i++)
            total += out[i].w + (i > first ? sep_w : 0);
        if (total <= max_w || first + 1 >= n)
            break;
        first++;
    }
    int x = ADDRESS_X + 4;
    if (first > 0)
        x += 18;
    for (unsigned i = first; i < n; i++) {
        out[i].x = x;
        x += out[i].w + sep_w;
    }
    if (first > 0) {
        for (unsigned i = 0; i < first; i++)
            out[i].w = 0;
    }
    return n;
}

bool breadcrumb_hit(const char *path, int width, int click_x, char out[PATH_CAP])
{
    int pw = address_end(width) - ADDRESS_X;
    if (pw < 46)
        return false;
    crumb_t crumbs[16];
    unsigned n = layout_crumbs(path, pw - 49, crumbs);
    for (unsigned i = 0; i < n; i++) {
        if (!crumbs[i].w)
            continue;
        if (click_x >= crumbs[i].x && click_x < crumbs[i].x + crumbs[i].w) {
            unsigned end = crumbs[i].end;
            if (end >= PATH_CAP)
                end = PATH_CAP - 1;
            memcpy(out, path, end);
            out[end] = '\0';
            return true;
        }
    }
    return false;
}

int column_x(const browser_t *b, int width, int column)
{
    int start = sidebar_width(b, width), end = width - TRACK;
    bool simple = b->simple;
    int area = end - start;
    int date = !simple && area >= 450 ? 105 : 0;
    int type = !simple && area >= 310 ? (area >= 490 ? 122 : 104) : 0;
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
    for (int i = 0; i < 4; i++)
        ciel_canvas_fill(c, x - 3 + i, y + (down ? i : 3 - i), 7 - 2 * i, 1, c->theme->foreground);
}

static void sort_arrow(ciel_canvas_t *c, int x, int y, bool down)
{
    for (int i = 0; i < 4; i++)
        ciel_canvas_fill(c, x - 3 + i, y + (down ? i : 3 - i), 7 - 2 * i, 1, c->theme->accent);
}

static void crumb_chevron(ciel_canvas_t *c, int x, int y)
{
    for (int i = 0; i < 3; i++) {
        ciel_canvas_fill(c, x + i, y + i, 2, 1, c->theme->muted);
        ciel_canvas_fill(c, x + i, y + 6 - i, 2, 1, c->theme->muted);
    }
    ciel_canvas_fill(c, x + 3, y + 3, 2, 1, c->theme->muted);
}

static void separator(ciel_canvas_t *c, int x, int y, int h)
{
    ciel_canvas_fill(c, x, y, 1, h, c->theme->border);
    ciel_canvas_fill(c, x + 1, y, 1, h, c->theme->surface);
}

static void toolbar(ciel_canvas_t *c, browser_t *b, int w)
{
    static const char *const left[] = {"back", "forward", "up", "home"};
    static const char *const right[] = {"refresh", "new_folder", "search"};
    int y = BAR + 11, end = address_end(w);
    ciel_canvas_gradient(c, 0, BAR, w, TOOLBAR, c->theme->panel_light, c->theme->panel);
    ciel_canvas_fill(c, 0, BAR, w, 1, c->theme->surface);
    ciel_canvas_fill(c, 0, BAR + TOOLBAR - 1, w, 1, c->theme->border);
    for (int i = 0; i < 4; i++)
        ciel_canvas_icon(c, left[i], 12 + i * BUTTON + (i == 3 ? 10 : 0), y, 16);
    separator(c, 106, y - 4, 24);
    int pw = end - ADDRESS_X;
    if (pw >= 46) {
        ciel_canvas_fill(c, ADDRESS_X, y - 4, pw, 24, c->theme->surface);
        ciel_canvas_frame(c, ADDRESS_X, y - 4, pw, 24, b->editing ? c->theme->accent : c->theme->border);
        if (b->editing)
            ciel_canvas_input(c, address_box(w), b->path, &b->edit, true);
        else {
            crumb_t crumbs[16];
            unsigned cn = layout_crumbs(b->path, pw - 49, crumbs);
            bool skipped = cn > 0 && crumbs[0].w == 0;
            if (skipped)
                ciel_canvas_text(c, ADDRESS_X + 6, y, 16, "...", c->theme->muted);
            for (unsigned i = 0; i < cn; i++) {
                if (!crumbs[i].w)
                    continue;
                if (i > 0 && crumbs[i - 1].w)
                    crumb_chevron(c, crumbs[i].x - 9, y + 5);
                char seg[64];
                unsigned slen = crumbs[i].end - crumbs[i].start;
                if (slen >= sizeof(seg))
                    slen = sizeof(seg) - 1;
                memcpy(seg, b->path + crumbs[i].start, slen);
                seg[slen] = '\0';
                bool last = (i + 1 == cn);
                if (last) {
                    ciel_canvas_fill(c, crumbs[i].x, y - 2, crumbs[i].w, 20, c->theme->panel);
                    ciel_canvas_frame(c, crumbs[i].x, y - 2, crumbs[i].w, 20, c->theme->border);
                }
                ciel_canvas_text(c, crumbs[i].x + 4, y, crumbs[i].w - 6, seg,
                                 last ? c->theme->foreground : c->theme->accent_light);
            }
        }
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
        ciel_canvas_fill(c, w - 32, y + 1 + 6 * i, 3, 3, c->theme->foreground);
        ciel_canvas_fill(c, w - 26, y + 2 + 6 * i, 11, 2, c->theme->foreground);
    }
}

ciel_tree_t sidebar_tree(const browser_t *b, int width, int height)
{
    return (ciel_tree_t){b->places, b->place_count, b->place_scroll,
                         7, LIST_Y + 8, sidebar_width(b, width) - 15,
                         sidebar_limit(b, width, height), ROW_H, !b->tree};
}

int sidebar_limit(const browser_t *b, int width, int height)
{
    int bottom = height - STATUS_H;
    if (b->tree || b->selected >= b->count ||
        (!b->pixels && strcmp(b->entries[b->selected].icon, "audio_file")))
        return bottom;
    int card = sidebar_width(b, width) * 2 / 3 + 55;
    if (bottom - card >= LIST_Y + 2 * ROW_H + 8)
        return bottom - card;
    return bottom;
}

static void preview_card(ciel_canvas_t *c, const browser_t *b, int side, int top, int bottom)
{
    const entry_t *e = &b->entries[b->selected];
    ciel_canvas_fill(c, 0, top, side, 1, c->theme->border);
    ciel_canvas_fill(c, 0, top + 1, side, 1, c->theme->surface);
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
        ciel_canvas_frame(c, x - 1, y - 1, iw + 2, ih + 2, c->theme->border);
        ciel_canvas_image(c, x, y, iw, ih, b->pixels, b->image_w, b->image_h);
        char dim[32], n[11];
        ciel_u32(dim, b->image_w);
        ciel_strlcpy(dim + strlen(dim), " x ", 4);
        ciel_u32(n, b->image_h);
        ciel_strlcpy(dim + strlen(dim), n, sizeof(dim) - strlen(dim));
        ciel_canvas_text(c, 10, bottom - 21, w, dim, c->theme->foreground);
        int size_x = side - 10 - (int)font_measure(c->font, size, 32);
        if (size_x > 14 + (int)font_measure(c->font, dim, 32))
            ciel_canvas_text(c, size_x, bottom - 21, w, size, c->theme->foreground);
    } else {
        ciel_canvas_icon(c, display_icon(e), (side - 48) / 2, top + 8, 48);
        ciel_canvas_text(c, 10, bottom - 61, w, e->type, c->theme->muted);
        ciel_canvas_text(c, 6, bottom - 21, side - 10, *b->audio ? b->audio : size, c->theme->foreground);
    }
    ciel_canvas_text(c, 10, bottom - 41, w, display_name(e), c->theme->foreground);
}

static void sidebar(ciel_canvas_t *c, const browser_t *b, int w, int h)
{
    int side = sidebar_width(b, w), y = BAR + TOOLBAR, bottom = h - STATUS_H;
    if (!side || c->tx >= side || c->ty + c->height <= y)
        return;
    ciel_canvas_gradient(c, 0, LIST_Y, side, bottom - LIST_Y, c->theme->background, c->theme->panel);
    ciel_canvas_split(c, &b->split, browser_split(w, h));
    ciel_canvas_sidebar_tabs(c, (ciel_box_t){0, y, side, HEADER}, "Places", "Tree", b->tree);
    int limit = sidebar_limit(b, w, h);
    ciel_canvas_tree(c, sidebar_tree(b, w, h));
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
        ciel_canvas_gradient(c, x, y, w, HEADER, c->theme->panel_light, c->theme->panel);
        ciel_canvas_fill(c, x, y, 1, HEADER, c->theme->surface);
        ciel_canvas_fill(c, x + w - 1, y, 1, HEADER, c->theme->border);
        ciel_canvas_fill(c, x, LIST_Y - 1, w, 1, c->theme->border);
        int tx = i == COL_SIZE ? x + w - 9 - (int)font_measure(c->font, titles[i], 16) : x + 9;
        ciel_canvas_text(c, tx, y + 4, w - 10, titles[i], c->theme->foreground);
        if (b->sort == i) {
            ciel_canvas_fill(c, x + 1, y, w - 2, 2, c->theme->accent);
            sort_arrow(c, i == COL_SIZE ? x + 12 : x + w - 12, y + 10, b->descending);
        }
    }
}

static void draw_row(ciel_canvas_t *c, const browser_t *b, unsigned i, int y, int *col)
{
    if (c->ty + c->height <= y || c->ty >= y + ROW_H)
        return;
    int start = col[0], width = col[COL_END] - start;
    const entry_t *e = &b->entries[i];
    bool active = b->marked ? (b->marked & (1ull << i)) != 0 : b->selected == i;
    uint32_t ink = active ? c->theme->accent_text : c->theme->foreground;
    if (active)
        ciel_canvas_selection(c, (ciel_box_t){start + 6, y, width - 7, ROW_H});
    if (c->tx < col[COL_SIZE] && c->tx + c->width > start) {
        ciel_canvas_icon(c, display_icon(e), start + 10, y + 3, 16);
        if (e->link) {
            ciel_canvas_fill(c, start + 9, y + 11, 9, 9, c->theme->surface);
            for (int j = 0; j < 7; j++)
                ciel_canvas_fill(c, start + 10 + ciel_link_arrow[j][0], y + 12 + j,
                                 ciel_link_arrow[j][1], 1, e->broken ? c->theme->danger : c->theme->accent);
        }
        ciel_canvas_text(c, start + 32, y + 3, col[COL_SIZE] - start - 37,
                         display_name(e), ink);
    }
    if (e->file.type == CIEL_DIRENT_FILE && col[COL_SIZE] < col[COL_TYPE]) {
        char size[24];
        file_size(size, e->file.size);
        int x = col[COL_TYPE] - 9 - (int)font_measure(c->font, size, 24);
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

ciel_scrollbar_t list_scrollbar(const browser_t *b, int w, int h)
{
    int x = w - TRACK, top = LIST_Y - HEADER, bottom = h - STATUS_H;
    int rows = (bottom - LIST_Y) / ROW_H;
    return (ciel_scrollbar_t){x, top, TRACK, bottom - top, b->scroll, rows, b->count};
}

static void status(ciel_canvas_t *c, const browser_t *b, int w, int h)
{
    int y = h - STATUS_H;
    ciel_canvas_gradient(c, 0, y, w, STATUS_H, c->theme->background, c->theme->panel);
    ciel_canvas_fill(c, 0, y, w, 1, c->theme->border);
    ciel_canvas_fill(c, 0, y + 1, w, 1, c->theme->surface);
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
    ciel_canvas_text(c, 10, y + 5, 90, text, c->theme->foreground);
    separator(c, 96, y + 4, 17);
    if (b->selected < b->count) {
        const ciel_dirent_t *e = &b->entries[b->selected].file;
        unsigned marked = 0;
        for (uint64_t mask = b->marked; mask; mask &= mask - 1)
            marked++;
        ciel_u32(text, marked ? marked : 1);
        ciel_strlcpy(text + strlen(text), " selected", 10);
        ciel_canvas_text(c, 114, y + 5, 93, text, c->theme->foreground);
        if (marked <= 1 && e->type == CIEL_DIRENT_FILE) {
            file_size(text, e->size);
            ciel_canvas_text(c, 210, y + 5, 100, text, c->theme->foreground);
        }
    }
    if (*b->filter) {
        ciel_canvas_text(c, 305, y + 5, 64, "Filter:", c->theme->foreground);
        ciel_canvas_text(c, 369, y + 5, w - 385, b->filter, c->theme->foreground);
    }
}

void paint_browser(ciel_canvas_t *c, browser_t *b)
{
    int w = c->surface_width, h = c->surface_height;
    if (c->ty < BAR + TOOLBAR)
        toolbar(c, b, w);
    int col[COL_END + 1];
    for (int i = 0; i <= COL_END; i++)
        col[i] = column_x(b, w, i);
    sidebar(c, b, w, h);
    if (c->tx + c->width > col[0]) {
        ciel_canvas_fill(c, col[0], LIST_Y, w - col[0], h - LIST_Y - STATUS_H, c->theme->surface);
        if (c->ty < LIST_Y)
            draw_header(c, b, col);
        ciel_rows_t rows = {LIST_Y, ROW_H, b->scroll, (h - STATUS_H - LIST_Y) / ROW_H, b->count};
        ciel_range_t range = ciel_canvas_rows(c, rows);
        for (int i = range.begin; i < range.end; i++)
            draw_row(c, b, i, LIST_Y + (i - rows.first) * ROW_H, col);
        if (!b->count)
            ciel_canvas_text(c, col[0] + 12, LIST_Y + 12, w - col[0] - 36,
                             *b->filter ? "No matching items" : "This folder is empty", c->theme->muted);
        ciel_canvas_scrollbar(c, list_scrollbar(b, w, h));
    }
    if (c->ty + c->height > h - STATUS_H)
        status(c, b, w, h);
}
