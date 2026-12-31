#pragma once

#include <stdint.h>

enum { PEN = 1, BRUSH, FONT, BITMAP };
typedef struct { int x, y, right, bottom; } rect_t;
typedef struct {
    int kind, width, height;
    unsigned color, *pixels, selected;
} object_t;
typedef struct {
    object_t *items[BITMAP + 1];
    object_t *owned;
    int x, y, transparent;
    unsigned text, background;
} dc_t;

static inline unsigned rgb(unsigned color)
{
    return (color & 255) << 16 | (color & 0xff00) | ((color >> 16) & 255);
}

object_t *bitmap(int w, int h);
void fill(dc_t *dc, int x, int y, int w, int h, unsigned color);
void label(dc_t *dc, int x, int y, const char *text, int count);
int present(int handle, const object_t *image);
