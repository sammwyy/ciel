#ifndef CIEL_CANVAS_H
#define CIEL_CANVAS_H

#include <ciel/desktop.h>
#include <stddef.h>

typedef struct { uint32_t scalar, slot; } ciel_glyph_map_t;
typedef struct {
    const uint8_t *glyphs;
    const ciel_glyph_map_t *map;
    unsigned count, capacity;
    const uint8_t *(*render)(void *context, uint32_t scalar);
    void *context;
} ciel_font_t;

/* 8x16 PSF2. The font borrows immutable bytes and caller-owned index
 * storage for its lifetime. Fonts without a Unicode table need no index. */
int ciel_font_psf2(ciel_font_t *font, const void *data, size_t bytes,
                   ciel_glyph_map_t *map, unsigned capacity);
const uint8_t *ciel_font_glyph(const ciel_font_t *font, uint32_t scalar);

/* Optional unhinted TrueType renderer for 8x16 cells. Keep the dedicated
 * seekable descriptor, face and caller-sized cache alive while painting. */
typedef struct { unsigned key; uint8_t rows[16]; } ciel_glyph_cache_t;
typedef struct {
    int fd, ascent, height;
    unsigned cmap, cmap_size, format, segments, loca, long_offsets, glyf, size, count;
    ciel_glyph_cache_t *cache;
    unsigned slots;
} ciel_truetype_t;
int ciel_font_truetype(ciel_font_t *font, ciel_truetype_t *face, int fd,
                       ciel_glyph_cache_t *cache, unsigned slots);
/* Borrow the process-wide profile font, or NULL for the built-in bitmap. */
const ciel_font_t *ciel_font_monospace(void);

/* Coordinates are surface-relative. Only the current tile is writable. */
typedef struct ciel_canvas {
    uint32_t *tile;
    int tx, ty, width, height;
    int surface_width, surface_height;
    const ciel_gui_theme_t *theme;
    const ciel_font_t *font; /* NULL selects the built-in bitmap. */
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
void ciel_canvas_image(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, const uint32_t *pixels,
                        unsigned source_width, unsigned source_height);

#endif
