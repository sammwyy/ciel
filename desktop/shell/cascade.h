#ifndef CIEL_CASCADE_H
#define CIEL_CASCADE_H

#include <ciel/window_manager.h>

typedef struct menu_item {
    const char *label, *icon; /* NULL label is a separator */
    unsigned action;
    const char *argument;
    struct menu_item *children;
    int count;
    const char *badge;
} menu_item_t;

typedef struct {
    rect_t frame;
    menu_item_t *items;
    int count, hot, first, limit;
} menu_panel_t;

typedef struct {
    menu_panel_t panels[3];
    int depth;
    uint64_t deadline;
    void (*activate)(const menu_item_t *);
    void (*context)(const menu_item_t *, int x, int y);
} cascade_t;

int cascade_height(const menu_item_t *items, int count);
void cascade_open(cascade_t *menu, menu_item_t *items, int count, int x, int bottom,
                  void (*activate)(const menu_item_t *));
rect_t cascade_bounds(const cascade_t *menu);
void cascade_draw(const cascade_t *menu);
bool cascade_tick(cascade_t *menu);
void cascade_key(cascade_t *menu, int code);
bool cascade_mouse(cascade_t *menu, const mouse_event_t *ev);

#endif
