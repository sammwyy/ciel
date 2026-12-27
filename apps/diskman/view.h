#ifndef DISKMAN_VIEW_H
#define DISKMAN_VIEW_H

#include "diskman.h"
#include <ciel/widgets.h>

enum { DISK_PAGE = 32, MIN_WIDTH = 592, MIN_HEIGHT = 342 };

typedef struct {
    ciel_box_t box;
    int row;
    unsigned gap_mib, gap_start;
} segment_t;

typedef struct {
    int width, height, top, first, visible, segments;
    bool show_map;
    segment_t map[DISK_PAGE * 3];
} disk_view_t;

void disk_layout(disk_view_t *v, int w, int h, const disk_t *rows, int n, int selected, bool more);
void disk_paint(const disk_view_t *v, ciel_canvas_t *c, const disk_t *rows, int n, int selected,
                bool admin, const char *message);
int disk_hit(const disk_view_t *v, int x, int y, unsigned *gap, unsigned *length);
ciel_dialog_t properties_dialog(int w, int h);
void disk_properties(ciel_canvas_t *c, const disk_t *row, unsigned gap_length);

#endif
