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
    return (ciel_box_t){ADDRESS_X, BAR + 7, address_end(width) - ADDRESS_X - 22, 24};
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
            if (tw > 128)
                tw = 128;
            out[n++] = (crumb_t){s, pos, 0, tw + 10};
        }
        if (pos < len && path[pos] == '/')
            pos++;
    }
    int sep_w = 10;
    unsigned first = 0;
    for (;;) {
        int total = 0;
        for (unsigned i = first; i < n; i++)
            total += out[i].w + (i > first ? sep_w : 0);
        if (total <= max_w || first + 1 >= n)
            break;
        first++;
    }
    int x = ADDRESS_X + 25;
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
    if (pw < 56)
        return false;
    crumb_t crumbs[16];
    unsigned n = layout_crumbs(path, pw - 52, crumbs);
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
    for (int i = 0; i < 4; i++)
        ciel_canvas_fill(c, x + i, y + i, 1, 7 - 2 * i, c->theme->muted);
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
    if (pw >= 56) {
        ciel_canvas_fill(c, ADDRESS_X, y - 4, pw, 24, c->theme->surface);
        ciel_canvas_frame(c, ADDRESS_X, y - 4, pw, 24, b->editing ? c->theme->accent : c->theme->border);
        if (b->editing) {
            ciel_canvas_input(c, address_box(w), b->path, &b->edit, true);
        } else {
            ciel_canvas_icon(c, "folder", ADDRESS_X + 5, y, 16);
            crumb_t crumbs[16];
            unsigned cn = layout_crumbs(b->path, pw - 52, crumbs);
            bool skipped = cn > 0 && crumbs[0].w == 0;
            if (skipped)
                ciel_canvas_text(c, ADDRESS_X + 25, y, 16, "...", c->theme->muted);
            for (unsigned i = 0; i < cn; i++) {
                if (!crumbs[i].w)
                    continue;
                if (i > 0 && crumbs[i - 1].w)
                    crumb_chevron(c, crumbs[i].x - 7, y + 5);
                char seg[64];
                unsigned slen = crumbs[i].end - crumbs[i].start;
                if (slen >= sizeof(seg))
                    slen = sizeof(seg) - 1;
                memcpy(seg, b->path + crumbs[i].start, slen);
                seg[slen] = '\0';
                bool last = (i + 1 == cn);
                if (last && cn > 1)
                    ciel_canvas_fill(c, crumbs[i].x, y - 3, crumbs[i].w, 22, c->theme->panel);
                ciel_canvas_text(c, crumbs[i].x + 5, y, crumbs[i].w - 8, seg,
                                 last ? c->theme->foreground : c->theme->muted);
            }
        }
        ciel_canvas_fill(c, end - 22, y - 3, 1, 22, c->theme->border);
        ciel_canvas_gradient(c, end - 21, y - 3, 20, 22, c->theme->panel_light, c->theme->panel);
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

int explorer_list_y(const browser_t *b)
{
    int top = BAR + TOOLBAR + (b->tab_count > 1 ? TAB_H : 0);
    return b->icons ? top + 4 : top + HEADER;
}

int explorer_icon_cols(const browser_t *b, int width)
{
    int area = width - TRACK - sidebar_width(b, width) - 12;
    int cols = area / ICON_CELL_W;
    return cols > 0 ? cols : 1;
}

int explorer_tab_hit(const browser_t *b, int width, int x, int y, bool *is_new, bool *is_close)
{
    *is_new = false;
    *is_close = false;
    if (b->tab_count <= 1)
        return -1;
    int ty = BAR + TOOLBAR;
    if (y < ty || y >= ty + TAB_H)
        return -1;
    int start = sidebar_width(b, width);
    int avail = width - start - 30;
    if (x < start || avail < 40)
        return -1;
    int tw = avail / b->tab_count;
    if (tw > 150) tw = 150;
    if (tw < 48) tw = 48;
    for (int i = 0; i < b->tab_count; i++) {
        int tx = start + i * tw;
        if (x >= tx && x < tx + tw) {
            if (x >= tx + tw - 18)
                *is_close = true;
            return i;
        }
    }
    int px = start + b->tab_count * tw + 2;
    if (b->tab_count < MAX_TABS && x >= px && x < px + 24)
        *is_new = true;
    return -1;
}

static void draw_tabs(ciel_canvas_t *c, const browser_t *b, int start, int w)
{
    if (b->tab_count <= 1)
        return;
    int y = BAR + TOOLBAR;
    int avail = w - start - 30;
    int tw = avail / b->tab_count;
    if (tw > 150) tw = 150;
    if (tw < 48) tw = 48;
    ciel_canvas_fill(c, start, y, w - start, TAB_H, c->theme->panel);
    ciel_canvas_fill(c, start, y + TAB_H - 1, w - start, 1, c->theme->border);
    int edges[MAX_TABS + 1];
    const char *empty[MAX_TABS];
    for (int i = 0; i < b->tab_count; i++) {
        edges[i] = start + i * tw;
        empty[i] = "";
    }
    edges[b->tab_count] = start + b->tab_count * tw;
    ciel_canvas_tabs(c, edges, y + 2, TAB_H - 2, empty, b->tab_count, b->active_tab);
    for (int i = 0; i < b->tab_count; i++) {
        int tx = edges[i];
        bool act = (i == b->active_tab);
        const char *lbl = b->tab_titles[i] ? b->tab_titles[i] : "/";
        ciel_canvas_text(c, tx + 7, y + (act ? 5 : 7), tw - 26, lbl,
                         act ? c->theme->foreground : c->theme->muted);
        ciel_canvas_text(c, tx + tw - 14, y + (act ? 5 : 7), 12, "x", c->theme->muted);
    }
    if (b->tab_count < MAX_TABS) {
        int px = edges[b->tab_count] + 4;
        ciel_canvas_button(c, px, y + 3, 22, TAB_H - 5, "+", false);
    }
}

static void draw_header(ciel_canvas_t *c, const browser_t *b, int *col)
{
    static const char *const titles[] = {"Name", "Size", "Type", "Modified"};
    int ly = explorer_list_y(b);
    int y = ly - HEADER;
    for (int i = 0; i < COL_END; i++) {
        int x = col[i], w = col[i + 1] - x;
        if (!w)
            continue;
        ciel_canvas_gradient(c, x, y, w, HEADER, c->theme->panel_light, c->theme->panel);
        ciel_canvas_fill(c, x, y, 1, HEADER, c->theme->surface);
        ciel_canvas_fill(c, x + w - 1, y, 1, HEADER, c->theme->border);
        ciel_canvas_fill(c, x, ly - 1, w, 1, c->theme->border);
        int tx = i == COL_SIZE ? x + w - 9 - (int)font_measure(c->font, titles[i], 16) : x + 9;
        ciel_canvas_text(c, tx, y + 4, w - 10, titles[i], c->theme->foreground);
        if (b->sort == i) {
            ciel_canvas_fill(c, x + 1, y, w - 2, 2, c->theme->accent);
            sort_arrow(c, i == COL_SIZE ? x + 12 : x + w - 12, y + 10, b->descending);
        }
    }
}

static bool entry_hidden(const entry_t *e)
{
    const char *name = e->file.name;
    const char *base = name;
    for (const char *s = name; *s; s++)
        if (*s == '/' && s[1])
            base = s + 1;
    return base[0] == '.';
}

static void draw_icon_card(ciel_canvas_t *c, const browser_t *b, unsigned i, int x, int y)
{
    const entry_t *e = &b->entries[i];
    bool hidden = entry_hidden(e);
    unsigned opacity = hidden ? 120u : 255u;
    bool active = b->marked ? (b->marked & (1ull << i)) != 0 : b->selected == i;
    if (active)
        ciel_canvas_selection(c, (ciel_box_t){x + 2, y + 2, ICON_CELL_W - 4, ICON_CELL_H - 4});
    if (i == b->selected && b->pixels && b->image_w && b->image_h) {
        int iw = 52, ih = iw * (int)b->image_h / (int)b->image_w;
        if (ih > 40) { ih = 40; iw = ih * (int)b->image_w / (int)b->image_h; }
        if (iw < 1) iw = 1;
        if (ih < 1) ih = 1;
        int ix = x + (ICON_CELL_W - iw) / 2, iy = y + 6 + (40 - ih) / 2;
        ciel_canvas_frame(c, ix - 1, iy - 1, iw + 2, ih + 2, c->theme->border);
        ciel_canvas_image_alpha(c, ix, iy, iw, ih, b->pixels, b->image_w, b->image_h, opacity);
    } else {
        int ix = x + (ICON_CELL_W - 32) / 2, iy = y + 10;
        ciel_canvas_icon_alpha(c, display_icon(e), ix, iy, 32, opacity);
        if (e->link) {
            ciel_canvas_fill(c, ix - 1, iy + 22, 10, 10, c->theme->surface);
            for (int j = 0; j < 7; j++)
                ciel_canvas_fill(c, ix + ciel_link_arrow[j][0], iy + 23 + j,
                                 ciel_link_arrow[j][1], 1,
                                 e->broken ? c->theme->danger : c->theme->accent);
        }
    }
    const char *name = display_name(e);
    int nw = (int)font_measure(c->font, name, 64);
    int max_w = ICON_CELL_W - 10;
    int tx = nw < max_w ? x + (ICON_CELL_W - nw) / 2 : x + 5;
    uint32_t ink = active ? c->theme->accent_text
                          : (hidden ? c->theme->muted : c->theme->foreground);
    ciel_canvas_text(c, tx, y + 50, max_w, name, ink);
}

static void draw_row(ciel_canvas_t *c, const browser_t *b, unsigned i, int y, int *col)
{
    if (c->ty + c->height <= y || c->ty >= y + ROW_H)
        return;
    int start = col[0], width = col[COL_END] - start;
    const entry_t *e = &b->entries[i];
    bool hidden = entry_hidden(e);
    unsigned opacity = hidden ? 120u : 255u;
    bool active = b->marked ? (b->marked & (1ull << i)) != 0 : b->selected == i;
    uint32_t ink = active ? c->theme->accent_text
                          : (hidden ? c->theme->muted : c->theme->foreground);
    if (active)
        ciel_canvas_selection(c, (ciel_box_t){start + 6, y, width - 7, ROW_H});
    if (c->tx < col[COL_SIZE] && c->tx + c->width > start) {
        ciel_canvas_icon_alpha(c, display_icon(e), start + 10, y + 3, 16, opacity);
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
    int ly = explorer_list_y(b);
    int x = w - TRACK, top = b->icons ? ly : ly - HEADER, bottom = h - STATUS_H;
    if (b->icons) {
        int cols = explorer_icon_cols(b, w);
        int vis_rows = (bottom - ly) / ICON_CELL_H;
        if (vis_rows < 1) vis_rows = 1;
        int total_rows = ((int)b->count + cols - 1) / cols;
        return (ciel_scrollbar_t){x, top, TRACK, bottom - top, b->scroll, vis_rows, total_rows};
    }
    int rows = (bottom - ly) / ROW_H;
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
        ciel_canvas_text(c, 305, y + 5, 64, b->recursive ? "Search:" : "Filter:", c->theme->foreground);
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
        int ly = explorer_list_y(b);
        if (b->tab_count > 1 && c->ty < BAR + TOOLBAR + TAB_H)
            draw_tabs(c, b, col[0], w);
        ciel_canvas_fill(c, col[0], ly, w - col[0], h - ly - STATUS_H, c->theme->surface);
        if (b->icons) {
            int cols = explorer_icon_cols(b, w);
            int vis_rows = (h - STATUS_H - ly) / ICON_CELL_H + 1;
            for (int r = 0; r < vis_rows; r++) {
                int cy = ly + r * ICON_CELL_H;
                if (cy >= h - STATUS_H)
                    break;
                for (int k = 0; k < cols; k++) {
                    unsigned idx = (b->scroll + (unsigned)r) * (unsigned)cols + (unsigned)k;
                    if (idx >= b->count)
                        break;
                    draw_icon_card(c, b, idx, col[0] + 6 + k * ICON_CELL_W, cy);
                }
            }
        } else {
            if (c->ty < ly)
                draw_header(c, b, col);
            ciel_rows_t rows = {ly, ROW_H, b->scroll, (h - STATUS_H - ly) / ROW_H, b->count};
            ciel_range_t range = ciel_canvas_rows(c, rows);
            for (int i = range.begin; i < range.end; i++)
                draw_row(c, b, i, ly + (i - rows.first) * ROW_H, col);
        }
        if (!b->count)
            ciel_canvas_text(c, col[0] + 12, ly + 12, w - col[0] - 36,
                             *b->filter ? "No matching items" : "This folder is empty", c->theme->muted);
        ciel_canvas_scrollbar(c, list_scrollbar(b, w, h));
    }
    if (c->ty + c->height > h - STATUS_H)
        status(c, b, w, h);
}
