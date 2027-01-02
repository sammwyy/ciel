#ifndef CIEL_GFX_H
#define CIEL_GFX_H

#include <ciel/types.h>
#include <uapi/ciel/desktop.h>
#include <uapi/ciel/display.h>
#include <uapi/ciel/settings.h>

typedef uint32_t color_t;

#define RGB(r, g, b) \
    ((color_t)(((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))
#define RGB_R(c) (((c) >> 16) & 0xFF)
#define RGB_G(c) (((c) >> 8) & 0xFF)
#define RGB_B(c) ((c) & 0xFF)

#define FONT_W 8
#define FONT_H 16

typedef struct {
    int x, y, w, h;
} rect_t;

typedef struct {
    uintptr_t phys;
    uint32_t *back;
    int width, height, pitch, bpp;
    int buf_bpp;
    int band_h;
    int band_y;
    bool active;
} fb_info_t;

static inline uint16_t rgb565(uint32_t c)
{
    return (uint16_t)(((c >> 8) & 0xf800u) | ((c >> 5) & 0x07e0u) | ((c >> 3) & 0x001fu));
}

static inline uint32_t rgb565_to_888(uint16_t p)
{
    uint32_t r = (p >> 11) & 0x1fu;
    uint32_t g = (p >> 5) & 0x3fu;
    uint32_t b = p & 0x1fu;
    return (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

static inline size_t fb_row_index(const fb_info_t *fb, int y)
{
    return (size_t)(fb->band_h > 0 ? y - fb->band_y : y);
}

static inline uint32_t fb_read_px(const fb_info_t *fb, int x, int y)
{
    size_t idx = fb_row_index(fb, y) * (size_t)fb->width + (size_t)x;
    return fb->buf_bpp == 16 ? rgb565_to_888(((const uint16_t *)fb->back)[idx]) : fb->back[idx];
}

static inline void fb_write_px(const fb_info_t *fb, int x, int y, uint32_t c)
{
    size_t idx = fb_row_index(fb, y) * (size_t)fb->width + (size_t)x;
    if (fb->buf_bpp == 16)
        ((uint16_t *)fb->back)[idx] = rgb565(c);
    else
        fb->back[idx] = c;
}

typedef uint32_t (*cursor_pixel_fn)(unsigned x, unsigned y);

bool             r3_gfx_acquire(void);
void             r3_gfx_release(bool restore_console);
bool             gfx_resize(ciel_display_mode_t mode);
bool             gfx_set_fit(bool enabled);
unsigned         gfx_fit_status(void);
bool             gfx_poll_window(uint64_t now);
const fb_info_t *gfx_info(void);
bool             gfx_active(void);
int              gfx_width(void);
int              gfx_height(void);

uint32_t gfx_present(void);
void     gfx_band_begin(int band_y, rect_t clip_rect);
void     gfx_band_end(void);
uint32_t gfx_present_band(rect_t area);
bool     gfx_apply_display_opts(ciel_display_opts_t *opts);
void     gfx_poll(void);
bool     gfx_uploading(void);
void     gfx_display_sleep(bool off);
void     gfx_hide_cursor(void);
bool     gfx_cursor(int x, int y, cursor_pixel_fn pixel, unsigned w, unsigned h);
bool     gfx_uses_wc(void);
void     gfx_mark_dirty(int x, int y, int w, int h);
void     gfx_mark_all_dirty(void);
bool     gfx_move_rect(rect_t src, int x, int y);
bool     gfx_can_accel(void);
void     gfx_begin_preview(rect_t src);
void     gfx_end_preview(void);
void     gfx_preview_hint(rect_t dst, int grip);
void     gfx_solid_hint(rect_t area);

void   gfx_clip_push(rect_t r);
void   gfx_clip_pop(void);
void   gfx_clip_reset(void);
rect_t gfx_clip_current(void);

void gfx_clear(color_t color);
void gfx_pixel(int x, int y, color_t color);
void gfx_blend_pixel(int x, int y, color_t color, uint8_t alpha);
void gfx_fill_rect(int x, int y, int w, int h, color_t color);
void gfx_rect(int x, int y, int w, int h, color_t color);
void gfx_hline(int x, int y, int w, color_t color);
void gfx_vline(int x, int y, int h, color_t color);
void gfx_gradient_v(int x, int y, int w, int h, color_t top, color_t bottom);
void gfx_bevel(int x, int y, int w, int h, color_t light, color_t dark);
void gfx_blend_rect(int x, int y, int w, int h, color_t color, uint8_t alpha);
void gfx_drop_shadow(rect_t r, int spread, uint8_t alpha);
void gfx_fill_circle(int cx, int cy, int radius, color_t color);
void gfx_blit_image(rect_t dst, const uint32_t *pixels, int width, int height);
void gfx_cover_image(rect_t dst, const uint32_t *pixels, unsigned width, unsigned height);
void gfx_blit_opaque(int x, int y, const uint32_t *pixels, int width, int height);

void gfx_char(int x, int y, char c, color_t fg);
void gfx_char_bg(int x, int y, char c, color_t fg, color_t bg);
void gfx_text(int x, int y, const char *s, color_t fg);
void gfx_text_bg(int x, int y, const char *s, color_t fg, color_t bg);
void gfx_text_n(int x, int y, const char *s, size_t n, color_t fg);
void gfx_text_alpha(int x, int y, const char *s, color_t fg, uint8_t alpha);
void gfx_text_n_alpha(int x, int y, const char *s, size_t n, color_t fg, uint8_t alpha);
void gfx_text_bold(int x, int y, const char *s, color_t fg);
void gfx_text_bold_alpha(int x, int y, const char *s, color_t fg, uint8_t alpha);
void gfx_text_mono(int x, int y, const char *s, color_t fg);
int  gfx_text_width(const char *s);
int  gfx_text_width_n(const char *s, size_t n);
int  gfx_text_bold_width(const char *s);

static inline rect_t rect_make(int x, int y, int w, int h) { return (rect_t){ x, y, w, h }; }
static inline bool rect_empty(rect_t r) { return r.w <= 0 || r.h <= 0; }
unsigned rect_subtract(rect_t a, rect_t b, rect_t out[4]);
static inline bool rect_contains(rect_t r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}
static inline rect_t rect_intersect(rect_t a, rect_t b)
{
    int x0 = MAX(a.x, b.x), y0 = MAX(a.y, b.y);
    int x1 = MIN(a.x + a.w, b.x + b.w), y1 = MIN(a.y + a.h, b.y + b.h);
    return (rect_t){ x0, y0, x1 - x0, y1 - y0 };
}

#endif
