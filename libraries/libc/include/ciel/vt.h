#pragma once
#include <stdint.h>

/* One incremental decoder per terminal, independent of its cell storage.
 * Cursor positions are zero based; erase spans are linear and half open. */
typedef struct {
    uint16_t params[12];
    uint8_t state, index, private_mode, hidden;
    uint8_t fg, bg, bold, inverse;
    unsigned saved_x, saved_y;
    unsigned x, y, first, end;
    unsigned upper, lower; /* zero lower means the current screen height */
    int scroll;
    uint8_t alternate;
} ciel_vt_t;

#define CIEL_VT_INIT { .fg = 7 }
enum { CIEL_VT_TEXT, CIEL_VT_SKIP, CIEL_VT_MOVE, CIEL_VT_ERASE, CIEL_VT_STYLE, CIEL_VT_CURSOR,
       CIEL_VT_SCROLL, CIEL_VT_ENTER, CIEL_VT_LEAVE };
int ciel_vt_feed(ciel_vt_t *vt, unsigned char c, unsigned cols, unsigned rows,
                 unsigned x, unsigned y);
uint8_t ciel_vt_color(const ciel_vt_t *vt);
