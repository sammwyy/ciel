#ifndef CIEL_CANVAS_H
#define CIEL_CANVAS_H

#include <ciel/desktop.h>
#include <font.h>
#include <stddef.h>

/* Coordinates are surface-relative. Only the current tile is writable. */
typedef struct ciel_canvas {
    uint32_t *tile;
    int tx, ty, width, height;
    int surface_width, surface_height;
    const ciel_gui_theme_t *theme;
    const font_t *font; /* NULL selects the built-in bitmap. */
} ciel_canvas_t;

/* Average XRGB channels independently, without carrying into adjacent bytes. */
static inline uint32_t ciel_color_midpoint(uint32_t a, uint32_t b)
{
    return (a & b) + (((a ^ b) & 0xfefefeu) >> 1);
}

void ciel_canvas_fill(ciel_canvas_t *canvas, int x, int y, int width,
                       int height, uint32_t color);
void ciel_canvas_frame(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, uint32_t color);
void ciel_canvas_gradient(ciel_canvas_t *canvas, int x, int y, int width,
                           int height, uint32_t top, uint32_t bottom);
void ciel_canvas_text(ciel_canvas_t *canvas, int x, int y, int max_width,
                       const char *value, uint32_t color);
void ciel_canvas_icon(ciel_canvas_t *canvas, const char *name,
                       int x, int y, unsigned size);
void ciel_canvas_icon_alpha(ciel_canvas_t *canvas, const char *name,
                            int x, int y, unsigned size, unsigned opacity);
void ciel_canvas_image(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, const uint32_t *pixels,
                        unsigned source_width, unsigned source_height);
void ciel_canvas_image_alpha(ciel_canvas_t *canvas, int x, int y, int width,
                             int height, const uint32_t *pixels,
                             unsigned source_width, unsigned source_height,
                             unsigned opacity);

#endif
