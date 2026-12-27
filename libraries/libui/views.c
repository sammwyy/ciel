#include <ciel/widgets.h>

static int visible(ciel_rows_t r)
{
    if (r.step <= 0 || r.first < 0 || r.first >= r.count || r.visible <= 0)
        return 0;
    return r.visible < r.count - r.first ? r.visible : r.count - r.first;
}

ciel_range_t ciel_canvas_rows(const ciel_canvas_t *c, ciel_rows_t r)
{
    int n = visible(r);
    int bottom = c->ty + c->height - r.top;
    if (!n || bottom <= 0)
        return (ciel_range_t){0};
    int a = c->ty <= r.top ? 0 : (c->ty - r.top) / r.step;
    int b = (bottom - 1) / r.step + 1;
    if (a >= n)
        return (ciel_range_t){0};
    return (ciel_range_t){r.first + a, r.first + (b > n ? n : b)};
}

int ciel_row_at(ciel_rows_t r, int y)
{
    if (y < r.top || !visible(r))
        return -1;
    int i = (y - r.top) / r.step;
    return i < visible(r) ? r.first + i : -1;
}

void ciel_canvas_grid(ciel_canvas_t *c, ciel_grid_t grid, ciel_cell_paint_t paint,
                      const void *context)
{
    ciel_rows_t rows = grid.rows;
    ciel_range_t range = ciel_canvas_rows(c, rows);
    const int *edges = grid.edges;
    if (!paint || !edges || grid.columns < 1 || edges[0] >= c->tx + c->width ||
        edges[grid.columns] <= c->tx)
        return;
    for (int i = range.begin; i < range.end; i++) {
        int y = rows.top + (i - rows.first) * rows.step;
        if (i == grid.selected)
            ciel_canvas_gradient(c, edges[0] + 1, y, edges[grid.columns] - edges[0] - 2,
                                 rows.step, 0x305fb6, 0x1f4f9e);
        for (int col = 0; col < grid.columns && edges[col] < c->tx + c->width; col++) {
            int width = edges[col + 1] - edges[col];
            if (width > 0 && edges[col + 1] > c->tx)
                paint(c, (ciel_cell_t){i, col, edges[col], y, width, rows.step,
                                       i == grid.selected}, context);
        }
    }
}

/* One traversal defines both painting and hit testing, including dividers. */
static int tree_rows(ciel_canvas_t *c, ciel_tree_t t, int hit_y)
{
    int y = t.y;
    if (t.first < 0 || t.step < 16 || !t.items)
        return -1;
    for (int i = t.first; i < t.count; i++) {
        const ciel_tree_item_t *p = &t.items[i];
        if (p->divider)
            y += 16;
        if ((c || hit_y >= 0) && y + t.step > t.bottom)
            return -1;
        if (hit_y >= y && hit_y < y + t.step)
            return i;
        if (c && y + t.step > c->ty && y - 9 < c->ty + c->height) {
            if (p->divider) {
                ciel_canvas_fill(c, t.x + 3, y - 9, t.width - 5, 1, c->theme->border);
                ciel_canvas_fill(c, t.x + 3, y - 8, t.width - 5, 1, 0xffffff);
            }
            if (p->current) {
                ciel_canvas_gradient(c, t.x, y, t.width, t.step, 0xe8edf6, 0xc4d1e5);
                ciel_canvas_frame(c, t.x, y, t.width, t.step, c->theme->border);
            }
            int x = t.x + 6 + p->indent * 12;
            if (p->indent && x < t.x + t.width) {
                ciel_canvas_fill(c, x - 9, y, 1, 12, c->theme->border);
                ciel_canvas_fill(c, x - 9, y + 11, 7, 1, c->theme->border);
            }
            if (x + 16 <= t.x + t.width) {
                ciel_canvas_icon(c, p->icon, x, y + (t.step - 16) / 2, 16);
                const char *label = p->label;
                int tx = x + 22, ty = y + (t.step - 16) / 2;
                if (t.capitalize && label && *label >= 'a' && *label <= 'z') {
                    char initial[2] = {*label++ - 'a' + 'A', 0};
                    ciel_canvas_text(c, tx, ty, t.x + t.width - tx, initial, c->theme->foreground);
                    tx += 8;
                }
                ciel_canvas_text(c, tx, ty, t.x + t.width - tx, label, c->theme->foreground);
            }
        }
        y += t.step;
    }
    return hit_y < 0 ? y : -1;
}

int ciel_tree_end(ciel_tree_t tree)
{
    return tree_rows(NULL, tree, -1);
}

int ciel_tree_at(ciel_tree_t tree, int x, int y)
{
    if (x < tree.x || x >= tree.x + tree.width || y < 0)
        return -1;
    return tree_rows(NULL, tree, y);
}

void ciel_canvas_tree(ciel_canvas_t *c, ciel_tree_t tree)
{
    tree_rows(c, tree, -1);
}
