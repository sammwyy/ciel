#ifndef CIEL_LIBC_WIDGETS_H
#define CIEL_LIBC_WIDGETS_H

#include <stdbool.h>
#include <stddef.h>
#include <ciel/libc.h>

#define CIEL_WIDGET_LIMIT 24u

typedef struct ciel_widget_view ciel_widget_view_t;
typedef struct ciel_canvas {
    ciel_widget_view_t *view;
    int tx, ty, width, height;
} ciel_canvas_t;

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
} ciel_widget_kind_t;

typedef struct {
    ciel_widget_kind_t kind;
    uint16_t id, parent;
    uint16_t min_width, min_height, flex;
    const char *text;
    char *input;
    uint16_t input_capacity;
    const char *const *items;
    unsigned item_count, selected, scroll;
    int x, y, width, height;
} ciel_widget_t;

struct ciel_widget_view {
    int handle;
    unsigned width, height;
    unsigned count;
    int focused;
    bool dirty;
    ciel_gui_theme_t theme;
    ciel_widget_t nodes[CIEL_WIDGET_LIMIT];
    void (*on_paint)(ciel_widget_view_t *view, ciel_canvas_t *canvas,
                     void *context);
    void (*on_action)(ciel_widget_view_t *view, unsigned id, void *context);
    void *context;
    uint32_t tile[CIEL_GUI_TILE_MAX_WIDTH * CIEL_GUI_TILE_MAX_HEIGHT];
};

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
int ciel_widget_flush(ciel_widget_view_t *view);
int ciel_widget_event(ciel_widget_view_t *view, const ciel_gui_event_t *event);
void ciel_widget_theme(ciel_widget_view_t *view,
                        const ciel_gui_theme_t *theme);
void ciel_widget_close(ciel_widget_view_t *view);
void ciel_canvas_fill(ciel_canvas_t *canvas, int x, int y, int width,
                       int height, uint32_t color);
void ciel_canvas_frame(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, uint32_t color);
void ciel_canvas_gradient(ciel_canvas_t *canvas, int x, int y, int width,
                           int height, uint32_t top, uint32_t bottom);
void ciel_canvas_text(ciel_canvas_t *canvas, int x, int y, int max_width,
                       const char *value, uint32_t color);
void ciel_canvas_button(ciel_canvas_t *canvas, int x, int y, int width,
                         int height, const char *label, bool active);
void ciel_canvas_icon(ciel_canvas_t *canvas, const char *name,
                       int x, int y, unsigned size);
void ciel_canvas_image(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, const uint32_t *pixels,
                        unsigned source_width, unsigned source_height);
void ciel_signal_init(ciel_signal_t *signal, uint32_t value);
int ciel_signal_watch(ciel_signal_t *signal, ciel_widget_view_t *view);
void ciel_signal_unwatch(ciel_signal_t *signal, ciel_widget_view_t *view);
void ciel_signal_set(ciel_signal_t *signal, uint32_t value);
uint32_t ciel_signal_get(const ciel_signal_t *signal);

#endif
