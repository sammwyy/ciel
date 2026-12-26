#ifndef CIEL_CHOOSER_H
#define CIEL_CHOOSER_H
#include <ciel/widgets.h>

/* A page of copied results, not an application limit. */
typedef struct {
    unsigned kind, first, selected, count;
    bool more;
    char key[CIEL_PATH_MAX];
    ciel_handler_t items[3];
} ciel_chooser_t;

enum { CIEL_CHOOSING, CIEL_CANCEL, CIEL_ONCE, CIEL_REMEMBER };
int ciel_chooser_begin(ciel_chooser_t *c, unsigned kind, const char *key);
void ciel_chooser_paint(const ciel_chooser_t *c, ciel_widget_view_t *view, ciel_canvas_t *canvas);
int ciel_chooser_event(ciel_chooser_t *c, ciel_widget_view_t *view, const ciel_gui_event_t *event);
#endif
