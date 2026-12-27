#include <ciel/widgets.h>

static int clamp_extent(ciel_split_layout_t l, int wanted)
{
    int span = l.stacked ? l.bounds.height : l.bounds.width;
    if (l.minimum < 1 || l.remaining < 1 || span <= l.remaining ||
        span - l.remaining < l.minimum)
        return 0;
    if (wanted < l.minimum)
        return l.minimum;
    return wanted > span - l.remaining ? span - l.remaining : wanted;
}

int ciel_split_extent(const ciel_split_t *s, ciel_split_layout_t l)
{
    return clamp_extent(l, s->preferred ? s->preferred : l.initial);
}

bool ciel_split_event(ciel_split_t *s, ciel_split_layout_t l, const ciel_gui_event_t *e)
{
    int extent = ciel_split_extent(s, l);
    if (!extent || e->type == CIEL_GUI_BLUR || e->type == CIEL_GUI_RESIZE ||
        e->type == CIEL_GUI_KEY) {
        s->dragging = false;
        return false;
    }
    if (e->type != CIEL_GUI_MOUSE)
        return false;
    int x = e->x - l.bounds.x, y = e->y - l.bounds.y;
    int along = l.stacked ? y : x;
    if (s->dragging) {
        bool release = (e->mods >> 8) & CIEL_GUI_MOUSE_LEFT;
        if (release || (e->mods & CIEL_GUI_MOUSE_LEFT))
            s->preferred = clamp_extent(l, along - s->grab);
        s->dragging = !release && (e->mods & CIEL_GUI_MOUSE_LEFT);
        return true;
    }
    if (!(e->code & CIEL_GUI_MOUSE_LEFT) || e->ch || x < 0 || y < 0 ||
        x >= l.bounds.width || y >= l.bounds.height || along < extent - 3 || along >= extent + 2)
        return false;
    s->grab = along - extent;
    s->dragging = true;
    return true;
}

void ciel_canvas_split(ciel_canvas_t *c, const ciel_split_t *s, ciel_split_layout_t l)
{
    int extent = ciel_split_extent(s, l);
    if (!extent)
        return;
    ciel_box_t b = l.bounds;
    uint32_t color = s->dragging ? c->theme->accent : c->theme->border;
    if (l.stacked)
        ciel_canvas_fill(c, b.x, b.y + extent - 1, b.width, 1, color);
    else
        ciel_canvas_fill(c, b.x + extent - 1, b.y, 1, b.height, color);
}

void ciel_canvas_selection(ciel_canvas_t *c, ciel_box_t b)
{
    ciel_canvas_gradient(c, b.x, b.y, b.width, b.height, c->theme->selection, c->theme->accent);
}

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

int ciel_grid_column(ciel_grid_t grid, int x)
{
    return grid.edges ? ciel_tab_at(grid.edges, grid.columns, x) : -1;
}

static ciel_cell_t grid_cell(ciel_grid_t g, int row, int col)
{
    int left = g.edges[col];
    return (ciel_cell_t){row, col, left, g.rows.top + (row - g.rows.first) * g.rows.step,
                         g.edges[col+1] - left, g.rows.step, row == g.selected};
}

bool ciel_grid_hit(ciel_grid_t grid, int x, int y, ciel_cell_t *cell)
{
    int row = ciel_row_at(grid.rows, y), col = ciel_grid_column(grid, x);
    if (row < 0 || col < 0 || !cell)
        return false;
    *cell = grid_cell(grid, row, col);
    return true;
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
            ciel_canvas_selection(c, (ciel_box_t){edges[0], y, edges[grid.columns] - edges[0], rows.step});
        for (int col = 0; col < grid.columns && edges[col] < c->tx + c->width; col++) {
            int width = edges[col + 1] - edges[col];
            if (width > 0 && edges[col + 1] > c->tx)
                paint(c, grid_cell(grid, i, col), context);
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
                ciel_canvas_fill(c, t.x + 3, y - 8, t.width - 5, 1, c->theme->surface);
            }
            if (p->current) {
                ciel_canvas_gradient(c, t.x, y, t.width, t.step, c->theme->panel_light,
                                     ciel_color_midpoint(c->theme->panel, c->theme->border));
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
