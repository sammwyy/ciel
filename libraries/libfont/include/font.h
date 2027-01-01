#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct { uint32_t scalar, slot; } glyph_map_t;

typedef struct {
    const uint8_t *glyphs;
    const glyph_map_t *map;
    unsigned count, capacity;
    const uint8_t *(*render)(void *context, uint32_t scalar);
    void *context;
} font_t;

typedef struct {
    unsigned width, height, ascent, descent;
} font_metrics_t;

typedef struct {
    uint32_t *pixels;
    int stride;
    int tx, ty, width, height;
    int surface_width;
} font_surface_t;

/* 8x16 PSF2. The font borrows immutable bytes and caller-owned index
 * storage for its lifetime. Fonts without a Unicode table need no index. */
int font_psf2(font_t *font, const void *data, size_t bytes,
                   glyph_map_t *map, unsigned capacity);
const uint8_t *font_glyph(const font_t *font, uint32_t scalar);

/* Optional unhinted TrueType renderer for 8x16 cells. Keep the dedicated
 * seekable descriptor, face and caller-sized cache alive while painting. */
typedef struct { unsigned key; uint8_t rows[16]; } glyph_cache_t;
typedef struct {
    int fd, ascent, height;
    unsigned cmap, cmap_size, format, segments, loca, long_offsets, glyf, size, count;
    glyph_cache_t *cache;
    unsigned slots;
} truetype_t;

int font_truetype(font_t *font, truetype_t *face, int fd,
                       glyph_cache_t *cache, unsigned slots);
/* Borrow the process-wide profile font, or NULL for the built-in AA mono. */
const font_t *font_monospace(void);
/* Built-in anti-aliased proportional UI fonts (regular and semibold). */
const font_t *font_ui(void);
const font_t *font_ui_bold(void);

/* Cell metrics, UTF-8 cluster pixel width and clipped XRGB8888 composition. */
void font_metrics(const font_t *font, font_metrics_t *out);
unsigned font_measure(const font_t *font, const char *utf8, size_t max_bytes);
unsigned font_draw(const font_t *font, const font_surface_t *surface,
                        int x, int y, int max_width, const char *utf8, uint32_t color);
#ifdef __cplusplus
}
#endif
