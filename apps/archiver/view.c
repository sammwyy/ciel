#include "archiver.h"
#include <ciel/string.h>
#include <string.h>

int arch_column_x(const archiver_t *a, int width, int column)
{
    int end = width - ARCH_TRACK;
    int path_w = (a->flat && width >= 540) ? 160 : 0;
    int type_w = width >= 360 ? 124 : 0;
    int size_w = width >= 260 ? 86 : 0;
    switch (column) {
    case COL_NAME: return 0;
    case COL_SIZE: return end - path_w - type_w - size_w;
    case COL_TYPE: return end - path_w - type_w;
    case COL_PATH: return end - path_w;
    default: return end;
    }
}

ciel_scrollbar_t arch_scrollbar(const archiver_t *a, int width, int height)
{
    int x = width - ARCH_TRACK;
    int top = ARCH_LIST_Y - ARCH_HEADER;
    int bottom = height - ARCH_STATUS_H;
    int visible = (bottom - ARCH_LIST_Y) / ARCH_ROW_H;
    if (visible < 1) visible = 1;
    return (ciel_scrollbar_t){x, top, ARCH_TRACK, bottom - top,
                              (int)a->scroll, visible, (int)a->row_count};
}

static void separator(ciel_canvas_t *c, int x, int y, int h)
{
    ciel_canvas_fill(c, x, y, 1, h, c->theme->border);
    ciel_canvas_fill(c, x + 1, y, 1, h, c->theme->surface);
}

static void arrow(ciel_canvas_t *c, int x, int y, bool down)
{
    for (int i = 0; i < 5; i++)
        ciel_canvas_fill(c, x - 4 + i, y + (down ? i : 4 - i), 9 - 2 * i, 1, c->theme->foreground);
}

static void draw_header(ciel_canvas_t *c, const archiver_t *a, const int col[COL_END + 1])
{
    static const char *const titles[] = {"Name", "Size", "Type", "Path"};
    const ciel_gui_theme_t *t = c->theme;
    int y = ARCH_LIST_Y - ARCH_HEADER;
    for (int i = 0; i < COL_END; i++) {
        int x = col[i], w = col[i + 1] - x;
        if (w <= 0)
            continue;
        ciel_canvas_gradient(c, x, y, w, ARCH_HEADER, t->panel_light, t->panel);
        ciel_canvas_fill(c, x, y, 1, ARCH_HEADER, t->surface);
        ciel_canvas_fill(c, x + w - 1, y, 1, ARCH_HEADER, t->border);
        ciel_canvas_fill(c, x, ARCH_LIST_Y - 1, w, 1, t->border);
        int tx = i == COL_SIZE ? x + w - 42 : x + 9;
        ciel_canvas_text(c, tx, y + 4, w - 12, titles[i], t->foreground);
        if (a->sort == i)
            arrow(c, i == COL_SIZE ? x + 12 : x + w - 12, y + 9, a->descending);
    }
}

static void draw_row(ciel_canvas_t *c, const archiver_t *a, unsigned i, int y,
                     const int col[COL_END + 1])
{
    if (c->ty + c->height <= y || c->ty >= y + ARCH_ROW_H)
        return;
    const arch_row_t *r = &a->rows[i];
    bool active = i == a->selected;
    uint32_t ink = active ? c->theme->accent_text : c->theme->foreground;
    int width = col[COL_END];
    if (active)
        ciel_canvas_selection(c, (ciel_box_t){4, y, width - 6, ARCH_ROW_H});
    if (c->tx < col[COL_SIZE]) {
        ciel_canvas_icon(c, r->icon, 10, y + 3, 16);
        ciel_canvas_text(c, 32, y + 3, col[COL_SIZE] - 38, r->name, ink);
    }
    if (!r->parent_link && col[COL_SIZE] < col[COL_TYPE] && (!r->dir || r->size)) {
        char sz[24];
        arch_format_size(sz, r->size);
        int sx = col[COL_TYPE] - 9 - (int)font_measure(c->font, sz, sizeof(sz));
        if (sx < col[COL_SIZE] + 4) sx = col[COL_SIZE] + 4;
        ciel_canvas_text(c, sx, y + 3, col[COL_TYPE] - sx - 4, sz,
                         r->dir && !active ? c->theme->muted : ink);
    }
    if (col[COL_TYPE] < col[COL_PATH])
        ciel_canvas_text(c, col[COL_TYPE] + 9, y + 3, col[COL_PATH] - col[COL_TYPE] - 12,
                         r->type, ink);
    if (col[COL_PATH] < col[COL_END])
        ciel_canvas_text(c, col[COL_PATH] + 9, y + 3, col[COL_END] - col[COL_PATH] - 12,
                         r->full_path, active ? ink : c->theme->muted);
}

static void draw_empty(ciel_canvas_t *c, const archiver_t *a, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    int cy = ARCH_LIST_Y + (h - ARCH_LIST_Y - ARCH_STATUS_H) / 2;
    if (a->format == ARCH_FMT_NONE) {
        ciel_canvas_icon(c, "menu_folder", w / 2 - 16, cy - 52, 32);
        const char *title = "Open an archive or compressed file";
        int tw = (int)font_measure(c->font, title, 128);
        ciel_canvas_text(c, (w - tw) / 2, cy - 10, w - 24, title, t->muted);
        const char *keys = "Ctrl+O  Open     Ctrl+N  New";
        ciel_canvas_text(c, (w - (int)font_measure(c->font, keys, 128)) / 2, cy + 16, w - 24, keys, t->foreground);
    } else if (a->creating) {
        ciel_canvas_text(c, 16, ARCH_LIST_Y + 14, w - 40,
                         a->format >= ARCH_FMT_GZ ? "Use Actions to add one file." : "Use Actions to add files or folders.",
                         t->muted);
    } else {
        ciel_canvas_text(c, 16, ARCH_LIST_Y + 14, w - 40,
                         "This archive folder is empty.", t->muted);
    }
}

static void draw_status(ciel_canvas_t *c, const archiver_t *a, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    int y = h - ARCH_STATUS_H;
    ciel_canvas_gradient(c, 0, y, w, ARCH_STATUS_H, t->background, t->panel);
    ciel_canvas_fill(c, 0, y, w, 1, t->border);
    ciel_canvas_fill(c, 0, y + 1, w, 1, t->surface);

    if (a->status_error || !a->format) {
        ciel_canvas_text(c, 8, y + 5, w - 16, *a->status ? a->status : "No archive open",
                         a->status_error ? t->danger : t->muted);
        return;
    }

    int x = 8;
    if (*a->password) {
        ciel_canvas_icon(c, "lock", x, y + 5, 16);
        x += 20;
    }
    const char *fmt = arch_format_name(a->format, a->creating);
    int width = (int)font_measure(c->font, fmt, 64);
    ciel_canvas_text(c, x, y + 5, width + 2, fmt, t->foreground);
    x += width + 9;
    separator(c, x, y + 4, 17);
    int right = w - 12;
    if (w >= 400) {
        char count[20], size[24];
        ciel_u32(count, a->entry_count);
        ciel_strlcpy(count + strlen(count), a->entry_count == 1 ? " item" : " items", 8);
        arch_format_size(size, a->total_bytes);
        right -= (int)font_measure(c->font, size, sizeof(size));
        ciel_canvas_text(c, right, y + 5, w - right, size, t->foreground);
        separator(c, right - 10, y + 4, 17);
        int cw = (int)font_measure(c->font, count, sizeof(count));
        right -= 20 + cw;
        ciel_canvas_text(c, right, y + 5, cw + 2, count, t->foreground);
        right -= 10;
        separator(c, right, y + 4, 17);
    }
    const char *location = !a->flat && *a->subdir ? a->subdir : a->status;
    if (!*location)
        location = a->creating ? "New archive" : arch_basename(a->archive_path);
    if (right > x + 20)
        ciel_canvas_text(c, x + 10, y + 5, right - x - 18, location, t->muted);
}

void arch_paint(ciel_canvas_t *c, const archiver_t *a)
{
    int w = c->surface_width, h = c->surface_height;
    int col[COL_END + 1];
    for (int i = 0; i <= COL_END; i++)
        col[i] = arch_column_x(a, w, i);

    ciel_canvas_fill(c, 0, ARCH_LIST_Y, w, h - ARCH_LIST_Y - ARCH_STATUS_H, c->theme->surface);
    if (c->ty < ARCH_LIST_Y)
        draw_header(c, a, col);

    if (a->row_count) {
        int visible = (h - ARCH_STATUS_H - ARCH_LIST_Y) / ARCH_ROW_H;
        if (visible < 1) visible = 1;
        ciel_rows_t rows = {ARCH_LIST_Y, ARCH_ROW_H, (int)a->scroll, visible, (int)a->row_count};
        ciel_range_t range = ciel_canvas_rows(c, rows);
        for (int i = range.begin; i < range.end; i++)
            draw_row(c, a, (unsigned)i, ARCH_LIST_Y + (i - rows.first) * ARCH_ROW_H, col);
    } else {
        draw_empty(c, a, w, h);
    }

    ciel_canvas_scrollbar(c, arch_scrollbar(a, w, h));
    if (c->ty + c->height > h - ARCH_STATUS_H)
        draw_status(c, a, w, h);
}
