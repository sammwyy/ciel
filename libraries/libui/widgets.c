#include <ciel/string.h>
#include <ciel/widgets.h>
#include "menu.h"

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

bool ciel_widget_roomy(void)
{
    return ciel_ioctl(0, CIEL_IOCTL_DISPLAY_ROOMY, 0) == 1;
}

static void layout(ciel_widget_view_t *view, unsigned parent, unsigned depth, bool incremental)
{
    if (depth >= CIEL_WIDGET_LIMIT)
        return;
    ciel_widget_t *container = &view->nodes[parent];
    if (container->kind != CIEL_WIDGET_COLUMN &&
        container->kind != CIEL_WIDGET_ROW &&
        container->kind != CIEL_WIDGET_PANEL)
        return;
    const int padding = container->kind == CIEL_WIDGET_PANEL ? 10 : 8;
    const int gap = 7;
    unsigned children = 0, flex_total = 0;
    int min_horizontal = 0, min_vertical = 0;
    for (unsigned i = parent + 1; i < view->count; i++) {
        ciel_widget_t *node = &view->nodes[i];
        if (node->parent != parent)
            continue;
        children++;
        min_horizontal += node->min_width;
        min_vertical += node->min_height;
        flex_total += node->flex;
    }
    if (!children)
        return;
    bool horizontal = container->kind == CIEL_WIDGET_ROW &&
                      container->width - padding * 2 >=
                          min_horizontal + (int)(children - 1) * gap;
    int available = (horizontal ? container->width : container->height) -
                    padding * 2 - (int)(children - 1) * gap;
    int free_space = maximum(0, available -
                            (horizontal ? min_horizontal : min_vertical));
    int cursor = (horizontal ? container->x : container->y) + padding;
    for (unsigned i = parent + 1; i < view->count; i++) {
        ciel_widget_t *node = &view->nodes[i];
        if (node->parent != parent)
            continue;
        int size = (horizontal ? node->min_width : node->min_height) +
                   (flex_total ? free_space * node->flex / flex_total : 0);
        int x = node->x, y = node->y, w = node->width, h = node->height;
        if (horizontal) {
            node->x = cursor;
            node->y = container->y + padding;
            node->width = maximum(0, size);
            node->height = maximum(0, container->height - 2 * padding);
        } else {
            node->x = container->x + padding;
            node->y = cursor;
            node->width = maximum(0, container->width - 2 * padding);
            node->height = maximum(0, size);
        }
        cursor += size + gap;
        if (incremental) {
            if (node->x == x && node->y == y && node->width == w && node->height == h)
                continue;
            ciel_widget_invalidate(view, x, y, w, h);
            ciel_widget_invalidate(view, node->x, node->y, node->width, node->height);
        }
        layout(view, i, depth + 1, incremental);
    }
}

void ciel_widget_minimum(ciel_widget_view_t *view, unsigned index, unsigned width, unsigned height)
{
    if (!view || !index || index >= view->count || width > UINT16_MAX || height > UINT16_MAX)
        return;
    ciel_widget_t *node = &view->nodes[index];
    if (node->min_width == width && node->min_height == height)
        return;
    node->min_width = width;
    node->min_height = height;
    if (view->on_layout)
        view->dirty = true;
    else if (!view->dirty)
        layout(view, node->parent, 0, true);
}

static void paint(ciel_widget_view_t *view, int tx, int ty, int tw, int th)
{
    const ciel_gui_theme_t *theme = &view->theme;
    ciel_canvas_t canvas = {
        .tile = view->tile, .tx = tx, .ty = ty, .width = tw, .height = th,
        .surface_width = view->width, .surface_height = view->height,
        .theme = theme,
        .font = font_ui(),
    };
    ciel_canvas_fill(&canvas, tx, ty, tw, th, theme->background);
    for (unsigned i = 1; i < view->count; i++) {
        ciel_widget_t *node = &view->nodes[i];
        int x = node->x, y = node->y, w = node->width, h = node->height;
        if (w <= 0 || h <= 0 || x >= tx + tw || y >= ty + th ||
            x + w <= tx || y + h <= ty)
            continue;
        switch (node->kind) {
        case CIEL_WIDGET_BANNER: {
            const font_t *saved = canvas.font;
            canvas.font = font_ui_bold();
            ciel_canvas_fill(&canvas, x, y, w, h, theme->accent);
            ciel_canvas_text(&canvas, x + 12, y + (h - 16) / 2,
                 maximum(0, w - 24), node->text, theme->accent_text);
            canvas.font = saved;
            break;
        }
        case CIEL_WIDGET_PANEL:
            ciel_canvas_fill(&canvas, x, y, w, h, theme->border);
            ciel_canvas_fill(&canvas, x + 1, y + 1,
                 maximum(0, w - 2), maximum(0, h - 2), theme->surface);
            break;
        case CIEL_WIDGET_CHECKBOX:
            ciel_canvas_checkbox(&canvas, x, y + (h - 16) / 2, w, node->text, node->value,
                                 view->focused == (int)i || view->hot == (int)i);
            break;
        case CIEL_WIDGET_PROGRESS:
            ciel_canvas_progress(&canvas, x, y, w, h, node->value, node->maximum);
            break;
        case CIEL_WIDGET_SLIDER:
            ciel_canvas_slider(&canvas, x, y + h / 2, w, node->value, node->maximum, 14);
            if (view->focused == (int)i || view->hot == (int)i)
                ciel_canvas_frame(&canvas, x, y, w, h, theme->accent);
            break;
        case CIEL_WIDGET_BUTTON:
            ciel_canvas_button(&canvas, x, y, w, h, node->text,
                               view->focused == (int)i || view->hot == (int)i);
            break;
        case CIEL_WIDGET_FIELD:
            ciel_canvas_input(&canvas, (ciel_box_t){x, y, w, h}, node->input ? node->input : "",
                              &node->edit, view->focused == (int)i);
            break;
        case CIEL_WIDGET_LABEL:
            ciel_canvas_text(&canvas, x + 2, y + (h - 16) / 2,
                 maximum(0, w - 4), node->text, theme->foreground);
            break;
        case CIEL_WIDGET_LIST: {
            ciel_canvas_fill(&canvas, x, y, w, h, theme->border);
            ciel_canvas_fill(&canvas, x + 1, y + 1,
                 maximum(0, w - 2), maximum(0, h - 2), theme->surface);
            ciel_rows_t rows = {y + 4, 20, node->scroll, (h - 8) / 20, node->item_count};
            ciel_range_t range = ciel_canvas_rows(&canvas, rows);
            for (int entry = range.begin; entry < range.end; entry++) {
                int iy = y + 4 + (entry - rows.first) * 20;
                bool selected = (unsigned)entry == node->selected;
                if (selected)
                    ciel_canvas_fill(&canvas, x + 2, iy, w - 4, 20,
                         theme->selection);
                const char *item = node->item_text ? node->item_text(entry, view->context)
                                                   : node->items[entry];
                ciel_canvas_text(&canvas, x + 9, iy + 2,
                     maximum(0, w - 18), item, selected ? theme->accent_text : theme->foreground);
            }
            break;
        }
        default:
            break;
        }
    }
    if (view->on_paint)
        view->on_paint(view, &canvas, view->context);
    if (view->menu.paint)
        view->menu.paint(view, &canvas);
    if (view->popup.count)
        paint_popup(&canvas, &view->popup);
}

void ciel_canvas_button(ciel_canvas_t *canvas, int x, int y, int width,
                         int height, const char *label, bool active)
{
    if (!canvas || width < 4 || height < 4)
        return;
    const ciel_gui_theme_t *theme = canvas->theme;
    ciel_canvas_gradient(canvas, x + 1, y + 1, width - 2, height - 2,
                         active ? theme->background : theme->panel_light,
                         active ? ciel_color_midpoint(theme->panel, theme->accent_light) : theme->panel);
    ciel_canvas_fill(canvas, x + 1, y + 1, width - 2, 1, theme->surface);
    ciel_canvas_frame(canvas, x, y, width, height,
                       active ? theme->accent : theme->border);
    if (label) {
        int tw = (int)font_measure(canvas->font, label, 256);
        int left = x + maximum(4, (width - tw) / 2);
        ciel_canvas_text(canvas, left, y + (height - 16) / 2,
                          maximum(0, width - (left - x) - 2), label, theme->foreground);
    }
}

int ciel_widget_open(ciel_widget_view_t *view, const char *title,
                      unsigned width, unsigned height)
{
    if (!view || ciel_gui_theme(&view->theme) < 0)
        return -1;
    view->custom_theme = false;
    view->handle = -1;
    view->on_layout = NULL;
    view->on_prepare = NULL;
    view->on_paint = NULL;
    view->on_action = NULL;
    view->context = NULL;
    view->menu = (ciel_menubar_t){0};
    view->popup = (ciel_popup_t){0};
    view->dirty_header = view->dirty_footer = 0;
    view->partial = false;
    view->batch = 0;
    view->hot = view->dragging = -1;
    memset(view->damage, 0, sizeof(view->damage));
    unsigned configured_width = 0, configured_height = 0;
    for (unsigned attempt = 0; attempt < 3; attempt++) {
        int handle = ciel_gui_open(title, width, height);
        if (handle >= 0) {
            ciel_gui_size_t size;
            if (ciel_gui_surface_size(handle, &size) == 0 &&
                ciel_gui_surface_config(handle,
                    minimum(size.width, CIEL_GUI_SURFACE_MAX_WIDTH),
                    minimum(size.height, CIEL_GUI_SURFACE_MAX_HEIGHT)) == 0) {
                view->handle = handle;
                configured_width = minimum(size.width,
                                           CIEL_GUI_SURFACE_MAX_WIDTH);
                configured_height = minimum(size.height,
                                            CIEL_GUI_SURFACE_MAX_HEIGHT);
                break;
            }
            ciel_gui_close(handle);
        }
        width = maximum(200, width * 3 / 4);
        height = maximum(160, height * 3 / 4);
    }
    if (view->handle < 0)
        return -1;
    view->width = configured_width;
    view->height = configured_height;
    view->count = 1;
    view->focused = -1;
    view->dirty = true;
    view->nodes[0] = (ciel_widget_t){ .kind = CIEL_WIDGET_COLUMN };
    return view->handle;
}

int ciel_widget_add(ciel_widget_view_t *view, unsigned parent,
                     ciel_widget_kind_t kind, unsigned id, const char *label,
                     unsigned min_width, unsigned min_height, unsigned flex)
{
    if (!view || parent >= view->count || view->count == CIEL_WIDGET_LIMIT ||
        id > UINT16_MAX || kind > CIEL_WIDGET_SLIDER ||
        min_width > UINT16_MAX || min_height > UINT16_MAX ||
        flex > UINT16_MAX)
        return -1;
    if (view->count == 1 && ciel_gui_hover(view->handle, CIEL_GUI_SURFACE_MAX_HEIGHT))
        return -1;
    unsigned index = view->count++;
    view->nodes[index] = (ciel_widget_t){
        .kind = kind, .id = id, .parent = parent, .text = label,
        .min_width = min_width, .min_height = min_height, .flex = flex,
        .maximum = kind == CIEL_WIDGET_CHECKBOX ? 1 : 100
    };
    view->dirty = true;
    return index;
}

int ciel_widget_field(ciel_widget_view_t *view, unsigned parent, unsigned id,
                       char *value, unsigned capacity, unsigned flex)
{
    if (!value || capacity < 2 || capacity > UINT16_MAX)
        return -1;
    int index = ciel_widget_add(view, parent, CIEL_WIDGET_FIELD, id, NULL,
                                 100, 32, flex);
    if (index >= 0) {
        view->nodes[index].input = value;
        view->nodes[index].input_capacity = capacity;
        ciel_input_begin(&view->nodes[index].edit, value, false);
        if (view->focused < 0)
            view->focused = index;
    }
    return index;
}

int ciel_widget_list(ciel_widget_view_t *view, unsigned parent, unsigned id,
                      unsigned min_height, unsigned flex)
{
    int index = ciel_widget_add(view, parent, CIEL_WIDGET_LIST, id, NULL,
                                 120, min_height, flex);
    if (index >= 0 && view->focused < 0)
        view->focused = index;
    return index;
}

static void invalidate_node(ciel_widget_view_t *v, int index);

static void bind_list(ciel_widget_view_t *view, unsigned index,
                      const char *const *items, const char *(*text)(unsigned, void *),
                      unsigned count, unsigned selected)
{
    if (!view || index >= view->count ||
        view->nodes[index].kind != CIEL_WIDGET_LIST)
        return;
    ciel_widget_t *node = &view->nodes[index];
    node->items = items;
    node->item_text = text;
    node->item_count = (items || text) && count <= INT32_MAX ? count : 0;
    node->selected = selected < node->item_count ? selected : 0;
    node->scroll = 0;
    invalidate_node(view, index);
}

void ciel_widget_list_items(ciel_widget_view_t *view, unsigned index,
                             const char *const *items, unsigned count, unsigned selected)
{
    bind_list(view, index, items, NULL, count, selected);
}

void ciel_widget_list_model(ciel_widget_view_t *view, unsigned index,
                            const char *(*text)(unsigned, void *), unsigned count,
                            unsigned selected)
{
    bind_list(view, index, NULL, text, count, selected);
}

enum { TW = CIEL_GUI_TILE_MAX_WIDTH, TH = CIEL_GUI_TILE_MAX_HEIGHT };
_Static_assert(CIEL_GUI_SURFACE_MAX_WIDTH <= TW * 64, "damage mask width");

void ciel_widget_invalidate(ciel_widget_view_t *v, int x, int y, int w, int h)
{
    if (!v || v->dirty || w <= 0 || h <= 0 || x >= (int)v->width || y >= (int)v->height ||
        x <= -w || y <= -h)
        return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    int right = x + minimum(w, (int)v->width - x) - 1;
    int bottom = y + minimum(h, (int)v->height - y) - 1;
    uint64_t mask = (UINT64_MAX >> (63 - right / TW)) & (UINT64_MAX << (x / TW));
    for (int row = y / TH; row <= bottom / TH; row++)
        v->damage[row] |= mask;
    v->partial = true;
}

static void invalidate_node(ciel_widget_view_t *v, int index)
{
    if (index <= 0 || index >= (int)v->count)
        return;
    const ciel_widget_t *n = v->nodes + index;
    ciel_widget_invalidate(v, n->x, n->y, n->width, n->height);
}

void ciel_widget_value(ciel_widget_view_t *v, unsigned index, unsigned value, unsigned max)
{
    if (!v || !index || index >= v->count)
        return;
    ciel_widget_t *n = v->nodes + index;
    if (n->kind == CIEL_WIDGET_CHECKBOX)
        max = 1;
    if (value > max)
        value = max;
    if (n->maximum == max && n->value == value)
        return;
    n->value = value;
    n->maximum = max;
    invalidate_node(v, index);
}

int ciel_widget_request_frame(ciel_widget_view_t *view)
{
    return view ? ciel_ioctl(0, CIEL_IOCTL_REQUEST_FRAME, view->handle) : -1;
}

int ciel_widget_flush(ciel_widget_view_t *view)
{
    if (!view || view->handle < 1)
        return -1;
    ciel_gui_size_t size;
    if (ciel_gui_surface_size(view->handle, &size) < 0)
        return -1;
    unsigned width = minimum(size.width, CIEL_GUI_SURFACE_MAX_WIDTH);
    unsigned height = minimum(size.height, CIEL_GUI_SURFACE_MAX_HEIGHT);
    if (!width || !height)
        return -1;
    if (!view->dirty && !view->partial && !view->dirty_header && !view->dirty_footer &&
        view->width == width && view->height == height)
        return 0;
    if (ciel_gui_surface_update(view->handle, CIEL_FRAME_BEGIN) < 0)
        return -1;
    if (view->width != width || view->height != height) {
        if (ciel_gui_surface_config(view->handle, width, height) == 0) {
            view->width = width;
            view->height = height;
        } else if (!view->width || !view->height) {
            ciel_gui_surface_update(view->handle, CIEL_FRAME_CANCEL);
            return -1;
        }
        /* An existing surface remains usable if a larger allocation fails. */
        view->dirty = true;
    }
    width = view->width;
    height = view->height;
    view->nodes[0].x = view->nodes[0].y = 0;
    view->nodes[0].width = width;
    view->nodes[0].height = height;
    if (view->dirty) {
        if (view->on_layout)
            view->on_layout(view, view->context);
        else
            layout(view, 0, 0, false);
    }
    if (view->on_prepare)
        view->on_prepare(view, view->context);
    for (unsigned i = 1; i < view->count; i++) {
        ciel_widget_t *n = &view->nodes[i];
        if (n->kind != CIEL_WIDGET_LIST)
            continue;
        unsigned page = maximum(1, (n->height - 8) / 20);
        if (n->selected < n->scroll)
            n->scroll = n->selected;
        else if (n->selected - n->scroll >= page)
            n->scroll = n->selected - page + 1;
    }
    ciel_widget_invalidate(view, 0, 0, width, minimum(height, view->dirty_header));
    int footer = minimum(height, view->dirty_footer);
    ciel_widget_invalidate(view, 0, height - footer, width, footer);
    for (unsigned y = 0; y < height; y += TH) {
        uint64_t mask = view->dirty ? UINT64_MAX : view->damage[y / TH];
        for (unsigned x = 0; mask && x < width; x += TW, mask >>= 1) {
            if (!(mask & 1))
                continue;
            unsigned tw = minimum(width - x, TW);
            unsigned th = minimum(height - y, TH);
            paint(view, x, y, tw, th);
            if (ciel_gui_surface_tile(view->handle, x, y, tw, th,
                                       view->tile) < 0) {
                ciel_gui_surface_update(view->handle, CIEL_FRAME_CANCEL);
                return -1;
            }
        }
    }
    if (ciel_gui_surface_update(view->handle, CIEL_FRAME_COMMIT) < 0)
        return -1;
    view->dirty = view->partial = false;
    memset(view->damage, 0, sizeof(view->damage));
    view->dirty_header = view->dirty_footer = 0;
    return 0;
}

int ciel_widget_read(ciel_widget_view_t *view, ciel_gui_event_t *event)
{
    if (!view || !event)
        return -1;
    int n = ciel_gui_event(view->handle, event);
    if (n == 1 && event->type == CIEL_GUI_THEME_CHANGED && !view->custom_theme &&
        !ciel_gui_theme(&view->theme))
        view->dirty = true;
    return n;
}

int ciel_widget_pump(ciel_widget_view_t *view, ciel_gui_event_t *event)
{
    if (!view || !event)
        return -1;
    if (view->batch && view->batch < 32) {
        ciel_wait_item_t window = {CIEL_WAIT_WINDOW, view->handle, CIEL_EVENT, 0};
        if (ciel_wait_many(&window, 1, 0) > 0) {
            view->batch++;
            return ciel_widget_read(view, event);
        }
    }
    if (ciel_widget_flush(view))
        return -1;
    view->batch = 1;
    return ciel_widget_read(view, event);
}

int ciel_widget_next(ciel_widget_view_t *view, int fd, unsigned *ready, ciel_gui_event_t *event)
{
    *ready = 0;
    if (fd >= 0) {
        ciel_wait_item_t items[] = {
            { CIEL_WAIT_WINDOW, view->handle, CIEL_EVENT, 0 },
            { CIEL_WAIT_FD, fd, CIEL_READABLE, 0 },
        };
        int result = ciel_wait_many(items, 2, CIEL_WAIT_FOREVER);
        if (result < 0)
            return result;
        *ready = items[1].ready;
        if (!items[0].ready)
            return 0;
    }
    return ciel_widget_read(view, event);
}

static bool interactive(ciel_widget_kind_t kind)
{
    return kind == CIEL_WIDGET_FIELD || kind == CIEL_WIDGET_BUTTON ||
           kind == CIEL_WIDGET_LIST || kind == CIEL_WIDGET_CHECKBOX ||
           kind == CIEL_WIDGET_SLIDER;
}

static int hit(ciel_widget_view_t *v, int x, int y)
{
    for (int i = (int)v->count - 1; i > 0; i--) {
        ciel_widget_t *n = v->nodes + i;
        if (interactive(n->kind) && x >= n->x && y >= n->y &&
            x < n->x + n->width && y < n->y + n->height)
            return i;
    }
    return -1;
}

static void change_value(ciel_widget_view_t *v, int index, unsigned value)
{
    ciel_widget_t *node = &v->nodes[index];
    if (node->value == value)
        return;
    ciel_widget_value(v, index, value, node->maximum);
    if (v->on_action)
        v->on_action(v, node->id, v->context);
}

static void select_row(ciel_widget_view_t *v, int index, unsigned row)
{
    ciel_widget_t *n = &v->nodes[index];
    unsigned old = n->selected;
    if (old == row)
        return;
    n->selected = row;
    unsigned page = maximum(1, (n->height - 8) / 20);
    if (old < n->scroll || old - n->scroll >= page ||
        row < n->scroll || row - n->scroll >= page) {
        invalidate_node(v, index);
        return;
    }
    ciel_widget_invalidate(v, n->x, n->y + 4 + (old - n->scroll) * 20, n->width, 20);
    ciel_widget_invalidate(v, n->x, n->y + 4 + (row - n->scroll) * 20, n->width, 20);
}

int ciel_widget_event(ciel_widget_view_t *view, const ciel_gui_event_t *event)
{
    if (!view || !event)
        return -1;
    if (event->type == CIEL_GUI_THEME_CHANGED)
        return 1;
    if (event->type == CIEL_GUI_BLUR || (event->type == CIEL_GUI_MOUSE &&
        !(event->mods & CIEL_GUI_MOUSE_LEFT)))
        view->dragging = -1;
    bool right = event->type == CIEL_GUI_MOUSE && (event->code & CIEL_GUI_MOUSE_RIGHT);
    if (view->popup.count || (right && (!view->menu.menus || view->menu.open < 0))) {
        int i = view->popup.count ? view->focused : hit(view, event->x, event->y);
        if (i > 0 && i < (int)view->count) {
            ciel_widget_t *node = &view->nodes[i];
            ciel_box_t box = {node->x, node->y, node->width, node->height};
            if (node->kind == CIEL_WIDGET_FIELD && node->input &&
                ciel_input_popup(view, event, box, &node->edit, node->input, node->input_capacity)) {
                view->focused = i;
                return 1;
            }
        }
        unsigned id;
        if (view->popup.count && popup_event(view, event, &id)) {
            if (id && view->on_action) {
                ciel_widget_flush(view);
                view->on_action(view, id, view->context);
            }
            return 1;
        }
    }
    if (view->menu.menus && menu_event(view, event))
        return 1;
    if (event->type == CIEL_GUI_RESIZE) {
        view->dirty = true;
        return 1;
    }
    if (view->count <= 1)
        return 0;
    if (event->type == CIEL_GUI_HOVER || event->type == CIEL_GUI_BLUR) {
        int i = event->type == CIEL_GUI_BLUR ? -1 : hit(view, event->x, event->y);
        if (view->hot != i) {
            invalidate_node(view, view->hot);
            invalidate_node(view, i);
            view->hot = i;
        }
        return 1;
    }
    if (event->type == CIEL_GUI_MOUSE &&
        ((event->code & CIEL_GUI_MOUSE_LEFT) || view->dragging > 0)) {
        int i = view->dragging > 0 ? view->dragging : hit(view, event->x, event->y);
        if (i < 0)
            return 0;
        ciel_widget_t *node = &view->nodes[i];
        if (view->focused != i || node->kind != CIEL_WIDGET_LIST) {
            invalidate_node(view, view->focused);
            invalidate_node(view, i);
        }
        view->focused = i;
        if (node->kind == CIEL_WIDGET_FIELD && node->input) {
            view->dragging = i;
            ciel_input_event(&node->edit, (ciel_box_t){node->x, node->y, node->width, node->height},
                             node->input, node->input_capacity, event);
        } else if (node->kind == CIEL_WIDGET_LIST) {
            ciel_rows_t rows = {node->y + 4, 20, node->scroll,
                                (node->height - 8) / 20, node->item_count};
            int row = ciel_row_at(rows, event->y);
            if (row >= 0)
                select_row(view, i, row);
        } else if (node->kind == CIEL_WIDGET_CHECKBOX)
            change_value(view, i, !node->value);
        else if (node->kind == CIEL_WIDGET_SLIDER && node->width > 14) {
            view->dragging = i;
            unsigned span = node->width - 14;
            unsigned dx = minimum(span, maximum(0, event->x - node->x - 7));
            change_value(view, i, dx * (node->maximum / span) +
                         (dx * (node->maximum % span) + span / 2) / span);
        } else if (node->kind == CIEL_WIDGET_BUTTON && view->on_action)
            view->on_action(view, node->id, view->context);
        return 1;
    }
    if (event->type != CIEL_GUI_KEY)
        return 0;
    if (event->code == CIEL_KEY_TAB) {
        unsigned index = view->focused < 0 ? 0 : view->focused;
        unsigned delta = event->mods & CIEL_MOD_SHIFT ? view->count - 1 : 1;
        for (unsigned i = 1; i <= view->count; i++) {
            index = (index + delta) % view->count;
            if (interactive(view->nodes[index].kind)) {
                invalidate_node(view, view->focused);
                view->focused = index;
                invalidate_node(view, index);
                return 1;
            }
        }
    }
    if (view->focused <= 0 || view->focused >= (int)view->count)
        return 0;
    ciel_widget_t *node = &view->nodes[view->focused];
    if (node->kind == CIEL_WIDGET_CHECKBOX &&
        (event->code == CIEL_KEY_ENTER || event->ch == ' ')) {
        change_value(view, view->focused, !node->value);
        return 1;
    }
    if (node->kind == CIEL_WIDGET_SLIDER) {
        unsigned value = node->value;
        switch (event->code) {
        case CIEL_KEY_HOME: value = 0; break;
        case CIEL_KEY_END: value = node->maximum; break;
        case CIEL_KEY_LEFT: if (value) value--; break;
        case CIEL_KEY_RIGHT: if (value < node->maximum) value++; break;
        default: return 0;
        }
        change_value(view, view->focused, value);
        return 1;
    }
    if (node->kind == CIEL_WIDGET_LIST && node->item_count) {
        int page = maximum(1, (node->height - 8) / 20);
        int next = node->selected;
        switch (event->code) {
        case CIEL_KEY_HOME: next = 0; break;
        case CIEL_KEY_END: next = node->item_count - 1; break;
        case CIEL_KEY_UP: next--; break;
        case CIEL_KEY_DOWN: next++; break;
        case CIEL_KEY_PAGEUP: next -= page; break;
        case CIEL_KEY_PAGEDOWN: next += minimum(page, node->item_count - 1 - next); break;
        default: break;
        }
        if (next != (int)node->selected) {
            select_row(view, view->focused, maximum(0, minimum(next, node->item_count - 1)));
            return 1;
        }
    }
    if (event->code == CIEL_KEY_ENTER || (node->kind == CIEL_WIDGET_BUTTON && event->ch == ' ')) {
        if (view->on_action &&
            (node->kind == CIEL_WIDGET_FIELD ||
             node->kind == CIEL_WIDGET_BUTTON ||
             node->kind == CIEL_WIDGET_LIST))
            view->on_action(view, node->id, view->context);
        invalidate_node(view, view->focused);
        return 1;
    }
    if (node->kind != CIEL_WIDGET_FIELD || !node->input)
        return 0;
    if (!ciel_input_event(&node->edit, (ciel_box_t){node->x, node->y, node->width, node->height},
                          node->input, node->input_capacity, event))
        return 0;
    invalidate_node(view, view->focused);
    return 1;
}

void ciel_widget_close(ciel_widget_view_t *view)
{
    if (view && view->handle > 0) {
        ciel_gui_close(view->handle);
        view->handle = 0;
    }
}

void ciel_widget_theme(ciel_widget_view_t *view,
                        const ciel_gui_theme_t *theme)
{
    if (view && (theme || !ciel_gui_theme(&view->theme))) {
        view->custom_theme = theme != NULL;
        if (theme)
            view->theme = *theme;
        view->dirty = true;
    }
}

void ciel_signal_init(ciel_signal_t *signal, uint32_t value)
{
    if (signal) {
        memset(signal, 0, sizeof(*signal));
        signal->value = value;
    }
}

int ciel_signal_watch(ciel_signal_t *signal, ciel_widget_view_t *view)
{
    if (!signal || !view)
        return -1;
    for (unsigned i = 0; i < 4; i++)
        if (signal->watchers[i] == view)
            return 0;
    for (unsigned i = 0; i < 4; i++)
        if (!signal->watchers[i]) {
            signal->watchers[i] = view;
            return 0;
        }
    return -1;
}

void ciel_signal_unwatch(ciel_signal_t *signal, ciel_widget_view_t *view)
{
    if (!signal)
        return;
    for (unsigned i = 0; i < 4; i++)
        if (signal->watchers[i] == view)
            signal->watchers[i] = NULL;
}

void ciel_signal_set(ciel_signal_t *signal, uint32_t value)
{
    if (!signal || signal->value == value)
        return;
    signal->value = value;
    signal->revision++;
    for (unsigned i = 0; i < 4; i++)
        if (signal->watchers[i])
            signal->watchers[i]->dirty = true;
}

uint32_t ciel_signal_get(const ciel_signal_t *signal)
{
    return signal ? signal->value : 0;
}
