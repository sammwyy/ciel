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
    unsigned hmtx, hmtx_size, num_hmetrics, units_per_em, is_fixed_pitch;
    glyph_cache_t *cache;
    unsigned slots;
} truetype_t;

int font_truetype(font_t *font, truetype_t *face, int fd,
                       glyph_cache_t *cache, unsigned slots);
/* Scalable anti-aliased TrueType rendering (8..48 px) for previews & viewers. */
int font_ttf_measure(truetype_t *face, unsigned pixel_size, const char *utf8);
int font_ttf_draw(truetype_t *face, const font_surface_t *surface,
                  int x, int y, int max_width, unsigned pixel_size,
                  const char *utf8, uint32_t color);
int font_ttf_draw_glyph(truetype_t *face, const font_surface_t *surface,
                        int x, int y, unsigned pixel_size,
                        uint32_t scalar, uint32_t color);

/* Borrow the process-wide profile font, or NULL for the built-in AA mono. */
const font_t *font_monospace(void);
void font_monospace_reload(void);
/* Built-in anti-aliased proportional UI fonts (regular and semibold). */
const font_t *font_ui(void);
const font_t *font_ui_bold(void);

/* Organized font library & management (/system/fonts, /data/fonts, ~/.fonts). */
enum {
    CIEL_FONT_FMT_UNKNOWN = 0,
    CIEL_FONT_FMT_TTF = 1,
    CIEL_FONT_FMT_OTF = 2,
    CIEL_FONT_FMT_PSF2 = 3
};

enum {
    CIEL_FONT_SCOPE_EXTERNAL = 0,
    CIEL_FONT_SCOPE_SYSTEM = 1, /* /system/fonts (factory built-in, read-only) */
    CIEL_FONT_SCOPE_GLOBAL = 2, /* /data/fonts (installed for all users) */
    CIEL_FONT_SCOPE_USER = 3    /* ~/.fonts (installed for current user) */
};

typedef struct {
    char path[512];
    char filename[64];
    char family[64];
    char style[32];
    char full_name[96];
    char version[48];
    char copyright[96];
    unsigned format;
    unsigned scope;
    unsigned glyphs;
    unsigned units_per_em;
    unsigned size_bytes;
    unsigned is_mono;
    unsigned supported;
} ciel_font_info_t;

int ciel_font_probe(const char *path, ciel_font_info_t *out);
unsigned ciel_font_scan(ciel_font_info_t *out, unsigned max_entries);
int ciel_font_check_installed(const char *src_path, ciel_font_info_t *match_out);
int ciel_font_install(const char *src_path, int system_wide,
                      char *installed_path, size_t out_size);
int ciel_font_uninstall(const char *path);
int ciel_font_get_mono(char *path, size_t size);
int ciel_font_set_mono(const char *path);

/* Cell metrics, UTF-8 cluster pixel width and clipped XRGB8888 composition. */
void font_metrics(const font_t *font, font_metrics_t *out);
unsigned font_measure(const font_t *font, const char *utf8, size_t max_bytes);
unsigned font_draw(const font_t *font, const font_surface_t *surface,
                        int x, int y, int max_width, const char *utf8, uint32_t color);
#ifdef __cplusplus
}
#endif
