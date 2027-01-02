#ifndef CIEL_LIBUI_WIDGETS_H
#define CIEL_LIBUI_WIDGETS_H

#include <stdbool.h>
#include <stddef.h>
#include <ciel/api.h>
#include <ciel/canvas.h>
#include <ciel/msgbox.h>

#define CIEL_WIDGET_LIMIT 24u

typedef struct ciel_widget_view ciel_widget_view_t;

/* Commands and text remain owned by the caller. No framebuffer is cached. */
typedef enum {
    CIEL_DRAW_FILL, CIEL_DRAW_FRAME, CIEL_DRAW_GRADIENT, CIEL_DRAW_TEXT,
    CIEL_DRAW_ICON, CIEL_DRAW_BUTTON, CIEL_DRAW_TOOL
} ciel_draw_op_t;
typedef struct {
    ciel_draw_op_t op;
    int16_t x, y, w, h;
    const char *label, *icon;
    uint32_t color, bottom;
} ciel_draw_command_t;
typedef struct {
    ciel_draw_command_t *commands;
    unsigned count, capacity;
} ciel_display_list_t;
typedef struct { const char *label, *icon; } ciel_tool_t;

bool ciel_display_append(ciel_display_list_t *list, ciel_draw_command_t command);
void ciel_canvas_replay(ciel_canvas_t *canvas, const ciel_display_list_t *list);
int ciel_toolbar_layout(ciel_display_list_t *list, const ciel_tool_t *tools,
                        unsigned count, int width, bool compact);
int ciel_toolbar_at(const ciel_display_list_t *list, int x, int y);

/* A viewport points into a model. Row ranges are absolute and half-open. */
typedef struct { int top, step, first, visible, count; } ciel_rows_t;
typedef struct { int begin, end; } ciel_range_t;
ciel_range_t ciel_canvas_rows(const ciel_canvas_t *c, ciel_rows_t rows);
int ciel_row_at(ciel_rows_t rows, int y);
typedef struct {
    ciel_rows_t rows;
    const int *edges;
    int columns, selected;
} ciel_grid_t;
typedef struct { int row, column, x, y, width, height; bool selected; } ciel_cell_t;
typedef void (*ciel_cell_paint_t)(ciel_canvas_t *, ciel_cell_t, const void *);
void ciel_canvas_grid(ciel_canvas_t *c, ciel_grid_t grid, ciel_cell_paint_t paint,
                      const void *context);
/* Duplicate edges hide a column. A header hit only needs the x coordinate. */
int ciel_grid_column(ciel_grid_t grid, int x);
bool ciel_grid_hit(ciel_grid_t grid, int x, int y, ciel_cell_t *cell);

/* Flattened visible branches: the model owns expansion and child loading. */
typedef struct {
    const char *label, *icon;
    unsigned indent;
    bool current, divider;
} ciel_tree_item_t;
typedef struct {
    const ciel_tree_item_t *items;
    int count, first, x, y, width, bottom, step;
    bool capitalize;
} ciel_tree_t;
int ciel_tree_end(ciel_tree_t tree);
int ciel_tree_at(ciel_tree_t tree, int x, int y);
void ciel_canvas_tree(ciel_canvas_t *c, ciel_tree_t tree);

typedef struct { int x, y, width, height; } ciel_box_t;
/* The divider belongs to the first pane; a zero extent hides that pane. */
typedef struct { int preferred, grab; bool dragging; } ciel_split_t;
typedef struct {
    ciel_box_t bounds;
    int initial, minimum, remaining;
    bool stacked;
} ciel_split_layout_t;
int ciel_split_extent(const ciel_split_t *split, ciel_split_layout_t layout);
bool ciel_split_event(ciel_split_t *split, ciel_split_layout_t layout, const ciel_gui_event_t *event);
void ciel_canvas_split(ciel_canvas_t *c, const ciel_split_t *split, ciel_split_layout_t layout);
void ciel_canvas_selection(ciel_canvas_t *c, ciel_box_t box);
/* Single-line edit state for widget fields and custom canvas layouts.
 * The caller owns the NUL-terminated buffer. */
typedef struct {
    unsigned caret, anchor, first;
    uint32_t last_click_ms;
    int16_t click_x;
    uint8_t clicks;
    bool dragging;
} ciel_input_edit_t;
void ciel_input_begin(ciel_input_edit_t *edit, const char *text, bool select_all);
bool ciel_input_event(ciel_input_edit_t *edit, ciel_box_t box, char *text, unsigned capacity,
                      const ciel_gui_event_t *event);
/* For custom fields, offer events here before handling modal shortcuts.
 * The menu uses the same selection and clipboard operations as Ctrl+X/C/V/A. */
bool ciel_input_popup(ciel_widget_view_t *view, const ciel_gui_event_t *event, ciel_box_t box,
                      ciel_input_edit_t *edit, char *text, unsigned capacity);
void ciel_canvas_input(ciel_canvas_t *canvas, ciel_box_t box, const char *text,
                       ciel_input_edit_t *edit, bool focused);
typedef struct { int first, highlight; bool expanded; } ciel_combo_t;
typedef struct {
    ciel_box_t field;
    int count, rows;
} ciel_combo_layout_t;
typedef void (*ciel_choice_text_t)(int index, char *text, size_t size, void *context);
void ciel_canvas_combo(ciel_canvas_t *c, ciel_box_t field, const char *text,
                       bool enabled, bool focused, bool expanded);
void ciel_canvas_choices(ciel_canvas_t *c, ciel_combo_layout_t layout, ciel_combo_t state,
                         ciel_choice_text_t text, void *context);
void ciel_combo_open(ciel_combo_t *state, ciel_combo_layout_t layout, int selected);
/* Returns true only when an expanded choice is accepted. */
bool ciel_combo_event(ciel_combo_t *state, ciel_combo_layout_t layout,
                      const ciel_gui_event_t *event);
typedef struct { ciel_box_t box; int count, gap; } ciel_radios_t;
void ciel_canvas_radios(ciel_canvas_t *c, ciel_radios_t group, const char *const *labels,
                        int selected);
int ciel_radio_at(ciel_radios_t group, int x, int y);
typedef struct {
    ciel_box_t box;
    const char *title, *accept, *cancel;
} ciel_dialog_t;
enum { CIEL_DIALOG_WAIT, CIEL_DIALOG_ACCEPT, CIEL_DIALOG_CANCEL };
void ciel_canvas_dialog(ciel_canvas_t *c, ciel_dialog_t dialog);
int ciel_dialog_event(ciel_dialog_t dialog, const ciel_gui_event_t *event);

#define CIEL_MENU_HEIGHT 24
typedef struct {
    const char *label, *icon;
    unsigned action;
} ciel_popup_item_t;

/* The caller retains the entries until dismissal. Actions must be positive. */
typedef struct {
    const ciel_popup_item_t *items;
    ciel_box_t box;
    int count, hot, first;
} ciel_popup_t;
void ciel_widget_popup(ciel_widget_view_t *view, int x, int y,
                       const ciel_popup_item_t *items, unsigned count);

typedef struct {
    const char *label;
    unsigned action;
    bool checked, disabled;
} ciel_menu_item_t;

typedef struct {
    const char *label;
    const ciel_menu_item_t *items;
    unsigned count;
} ciel_menu_t;

#define CIEL_MENU(title, entries) {title, entries, sizeof(entries) / sizeof((entries)[0])}

typedef struct {
    const ciel_menu_t *menus;
    int count, hot, open, item;
    void (*paint)(ciel_widget_view_t *, ciel_canvas_t *);
} ciel_menubar_t;

typedef struct {
    uint32_t value;
    uint32_t revision;
    ciel_widget_view_t *watchers[4];
} ciel_signal_t;

typedef enum {
    CIEL_WIDGET_COLUMN,
    CIEL_WIDGET_ROW,
    CIEL_WIDGET_PANEL,
    CIEL_WIDGET_LABEL,
    CIEL_WIDGET_BUTTON,
    CIEL_WIDGET_FIELD,
    CIEL_WIDGET_LIST,
    CIEL_WIDGET_BANNER,
    CIEL_WIDGET_CHECKBOX,
    CIEL_WIDGET_PROGRESS,
    CIEL_WIDGET_SLIDER,
} ciel_widget_kind_t;

typedef struct {
    ciel_widget_kind_t kind;
    uint16_t id, parent;
    uint16_t min_width, min_height, flex;
    const char *text;
    char *input;
    uint16_t input_capacity;
    ciel_input_edit_t edit;
    const char *const *items;
    const char *(*item_text)(unsigned index, void *context);
    unsigned item_count, selected, scroll;
    unsigned value, maximum;
    int x, y, width, height;
} ciel_widget_t;

struct ciel_widget_view {
    int handle;
    unsigned width, height;
    unsigned count;
    int focused;
    bool dirty;
    unsigned dirty_header, dirty_footer;
    uint64_t damage[CIEL_GUI_SURFACE_MAX_HEIGHT / CIEL_GUI_TILE_MAX_HEIGHT];
    bool partial;
    int hot, dragging;
    unsigned batch;
    ciel_menubar_t menu;
    ciel_popup_t popup;
    ciel_gui_theme_t theme;
    bool custom_theme;
    ciel_widget_t nodes[CIEL_WIDGET_LIMIT];
    void (*on_layout)(ciel_widget_view_t *view, void *context);
    void (*on_prepare)(ciel_widget_view_t *view, void *context);
    void (*on_paint)(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                     void *context);
    void (*on_action)(ciel_widget_view_t *view, unsigned id, void *context);
    void *context;
    uint32_t tile[CIEL_GUI_TILE_MAX_WIDTH * CIEL_GUI_TILE_MAX_HEIGHT];
};

bool ciel_widget_roomy(void);
/* The caller retains the menu descriptors. Pass events through
 * ciel_widget_event; selected actions are delivered to view->on_action.
 * Pass NULL, 0 to remove the bar and stop tracking hover. */
int ciel_widget_menus(ciel_widget_view_t *view, const ciel_menu_t *menus, unsigned count);
int ciel_widget_open(ciel_widget_view_t *view, const char *title,
                      unsigned width, unsigned height);
int ciel_widget_add(ciel_widget_view_t *view, unsigned parent,
                     ciel_widget_kind_t kind, unsigned id, const char *text,
                     unsigned min_width, unsigned min_height, unsigned flex);
int ciel_widget_field(ciel_widget_view_t *view, unsigned parent, unsigned id,
                       char *text, unsigned capacity, unsigned flex);
int ciel_widget_list(ciel_widget_view_t *view, unsigned parent, unsigned id,
                      unsigned min_height, unsigned flex);
void ciel_widget_list_items(ciel_widget_view_t *view, unsigned index,
                             const char *const *items, unsigned count,
                             unsigned selected);
void ciel_widget_list_model(ciel_widget_view_t *view, unsigned index,
                            const char *(*text)(unsigned, void *), unsigned count,
                            unsigned selected);
int ciel_widget_flush(ciel_widget_view_t *view);
/* Request one CIEL_GUI_FRAME event without replacing the window timer. */
int ciel_widget_request_frame(ciel_widget_view_t *view);
/* Coordinates are relative to the client. Invalidations coalesce until flush. */
void ciel_widget_invalidate(ciel_widget_view_t *view, int x, int y, int width, int height);
/* Reflow the affected siblings and descendants. Custom layouts run on flush. */
void ciel_widget_minimum(ciel_widget_view_t *view, unsigned index, unsigned width, unsigned height);
void ciel_widget_value(ciel_widget_view_t *view, unsigned index, unsigned value, unsigned maximum);
/* Read input and refresh the palette on CIEL_GUI_THEME_CHANGED. */
int ciel_widget_read(ciel_widget_view_t *view, ciel_gui_event_t *event);
/* Block for input after painting, then drain a bounded batch before painting again. */
int ciel_widget_pump(ciel_widget_view_t *view, ciel_gui_event_t *event);
/* 1 = window event, 0 = descriptor only, negative = error. Check ready
 * in either successful case. Pass a negative descriptor for GUI only. */
int ciel_widget_next(ciel_widget_view_t *view, int fd, unsigned *ready, ciel_gui_event_t *event);
int ciel_widget_event(ciel_widget_view_t *view, const ciel_gui_event_t *event);
/* A NULL override returns the view to live system colors. */
void ciel_widget_theme(ciel_widget_view_t *view,
                        const ciel_gui_theme_t *theme);
void ciel_widget_close(ciel_widget_view_t *view);
void ciel_canvas_button(ciel_canvas_t *canvas, int x, int y, int width,
                         int height, const char *label, bool active);
void ciel_canvas_checkbox(ciel_canvas_t *canvas, int x, int y, int width,
                          const char *label, bool checked, bool active);
void ciel_canvas_progress(ciel_canvas_t *canvas, int x, int y, int width, int height,
                          unsigned value, unsigned maximum);
void ciel_canvas_slider(ciel_canvas_t *canvas, int x, int center, int width,
                        unsigned value, unsigned maximum, int knob);
ciel_box_t ciel_slider_thumb(int x, int center, int width,
                             unsigned value, unsigned maximum, int knob);
void ciel_canvas_tabs(ciel_canvas_t *canvas, const int *edges, int y, int height,
                      const char *const *labels, int count, int selected);
int ciel_tab_at(const int *edges, int count, int x);
/* Equal-width tab strip. Supply count + 1 edges. Mouse hits and Ctrl+Tab
 * return a tab index; unhandled events return -1. */
void ciel_tabs_layout(ciel_box_t box, int *edges, int count);
int ciel_tabs_event(ciel_box_t box, const int *edges, int count, int selected,
                    const ciel_gui_event_t *event);
/* Two side-by-side tabs with a single baseline and an open active edge. */
void ciel_canvas_sidebar_tabs(ciel_canvas_t *canvas, ciel_box_t box,
                              const char *left, const char *right, bool second);
typedef struct {
    int x, y, width, height, first, visible, count;
} ciel_scrollbar_t;
void ciel_canvas_scrollbar(ciel_canvas_t *canvas, ciel_scrollbar_t bar);
int ciel_scrollbar_position(ciel_scrollbar_t bar, int y);
void ciel_signal_init(ciel_signal_t *signal, uint32_t value);
int ciel_signal_watch(ciel_signal_t *signal, ciel_widget_view_t *view);
void ciel_signal_unwatch(ciel_signal_t *signal, ciel_widget_view_t *view);
void ciel_signal_set(ciel_signal_t *signal, uint32_t value);
uint32_t ciel_signal_get(const ciel_signal_t *signal);

#endif
