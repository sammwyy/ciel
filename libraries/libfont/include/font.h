#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uint32_t scalar, slot; } ciel_glyph_map_t;

typedef struct {
    const uint8_t *glyphs;
    const ciel_glyph_map_t *map;
    unsigned count, capacity;
    const uint8_t *(*render)(void *context, uint32_t scalar);
    void *context;
} ciel_font_t;

typedef struct {
    unsigned width, height, ascent, descent;
} ciel_font_metrics_t;

typedef struct {
    uint32_t *pixels;
    int stride;
    int tx, ty, width, height;
    int surface_width;
} ciel_font_surface_t;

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

/* Cell metrics, UTF-8 cluster pixel width and clipped XRGB8888 composition. */
void ciel_font_metrics(const ciel_font_t *font, ciel_font_metrics_t *out);
unsigned ciel_font_measure(const ciel_font_t *font, const char *utf8, size_t max_bytes);
unsigned ciel_font_draw(const ciel_font_t *font, const ciel_font_surface_t *surface,
                        int x, int y, int max_width, const char *utf8, uint32_t color);
#ifdef __cplusplus
}
#endif
