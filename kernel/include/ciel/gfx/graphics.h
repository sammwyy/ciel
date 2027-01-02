/* Graphics: linear framebuffer, double buffering and drawing primitives.
 *
 * All drawing happens into a system-memory back buffer; gfx_present() copies
 * only the changed regions into the adapter's linear framebuffer.
 */
#ifndef CIEL_GFX_H
#define CIEL_GFX_H

#include <ciel/boot_info.h>
#include <ciel/kernel.h>
#include <ciel/types.h>
#include <uapi/ciel/desktop.h>
#include <uapi/ciel/display.h>
#include <uapi/ciel/gpu3d.h>
#include <uapi/ciel/settings.h>

typedef uint32_t color_t;

#define RGB(r, g, b)                                                          \
    ((color_t)(((uint32_t)(r) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(b)))
#define RGB_R(c) (((c) >> 16) & 0xFF)
#define RGB_G(c) (((c) >> 8) & 0xFF)
#define RGB_B(c) ((c) & 0xFF)

static inline uint16_t rgb565(color_t c)
{
    return ((c >> 8) & 0xf800) | ((c >> 5) & 0x07e0) | ((c >> 3) & 0x001f);
}

static inline color_t rgb565_to_888(uint16_t p)
{
    uint32_t r = (p >> 11) & 0x1fu;
    uint32_t g = (p >> 5) & 0x3fu;
    uint32_t b = p & 0x1fu;
    return (((r << 3) | (r >> 2)) << 16) |
           (((g << 2) | (g >> 4)) << 8)  |
           ((b << 3) | (b >> 2));
}

#define FONT_W 8
#define FONT_H 16

typedef struct {
    int x, y, w, h;
} rect_t;

typedef struct {
    uintptr_t phys;    /* linear framebuffer address                */
    uint32_t *back;    /* system memory back/band buffer            */
    int       width;
    int       height;
    int       pitch;   /* framebuffer bytes per scanline            */
    int       bpp;     /* hardware display depth (16 or 32)         */
    int       buf_bpp; /* backbuffer format: 16 (RGB565) or 32      */
    int       band_h;  /* 0 = full screen, >0 = band buffer rows    */
    int       band_y;  /* top screen Y mapped at band buffer row 0  */
    bool      active;
} fb_info_t;

static inline size_t fb_row_index(const fb_info_t *fb, int y)
{
    return (size_t)(fb->band_h ? (y - fb->band_y) : y);
}

static inline color_t fb_read_px(const fb_info_t *fb, int x, int y)
{
    size_t idx = fb_row_index(fb, y) * (size_t)fb->width + (size_t)x;
    if (fb->buf_bpp == 16)
        return rgb565_to_888(((const uint16_t *)fb->back)[idx]);
    return fb->back[idx];
}

static inline void fb_write_px(const fb_info_t *fb, int x, int y, color_t c)
{
    size_t idx = fb_row_index(fb, y) * (size_t)fb->width + (size_t)x;
    if (fb->buf_bpp == 16)
        ((uint16_t *)fb->back)[idx] = rgb565(c);
    else
        fb->back[idx] = c;
}

extern const uint8_t font8x16[256][16];

/* Mode setting */
typedef uint32_t (*cursor_pixel_fn)(unsigned x, unsigned y);
/* A NULL pixel callback hides an existing hardware cursor. */
typedef bool (*display_cursor_fn)(int x, int y, cursor_pixel_fn pixel, unsigned w, unsigned h);

/* Optional DMA presentation over a working linear framebuffer fallback.
 * Stop must release the device's reference before the back buffer changes. */
typedef struct {
    bool (*present)(const fb_info_t *fb, const rect_t *areas, size_t count);
    bool (*poll)(void);
    bool (*uploading)(void);
    bool (*copy)(rect_t dst, rect_t src);
    /* Replicate the top-left back-buffer pixel across a known solid area. */
    bool (*fill)(rect_t dst, unsigned stride_pixels);
    bool (*snapshot)(rect_t src);
    bool (*scale)(rect_t dst, rect_t src, rect_t keep);
    display_cursor_fn cursor;
    bool (*blank)(const fb_info_t *fb, bool off);
    void (*stop)(void);
} display_scanout_t;

typedef struct {
    const char *name;
    bool (*probe)(uintptr_t *address);
    bool (*supports)(uint16_t width, uint16_t height, uint16_t bpp);
    bool (*set_mode)(uint16_t width, uint16_t height, uint16_t bpp, unsigned *pitch);
    void (*disable)(void);
    void (*update)(const rect_t *areas, size_t count);
    void (*stop_updates)(void);
    /* Optional synchronous scanout operations. NULL source means fill. */
    bool (*accel)(rect_t dst, const rect_t *src, color_t color);
    bool (*adopt)(const boot_framebuffer_t *mode);
    const display_scanout_t *scanout;
    display_cursor_fn cursor;
    bool virtual_modes;
    uint32_t vram_kib;
} display_driver_t;
void gfx_register_display(const display_driver_t *driver);
typedef struct {
    const char *name;
    bool (*submit)(const ciel_gpu3d_submit_t *req,
                   const ciel_gpu3d_vert_t *verts,
                   uint32_t *pixels);
    uint32_t (*vram_used_kib)(void);
} gpu3d_driver_t;
void gfx_register_gpu3d(const gpu3d_driver_t *driver);
void gfx_unregister_gpu3d(const gpu3d_driver_t *driver);
bool gfx_has_gpu3d(void);
int  gfx_gpu3d_submit(const ciel_gpu3d_submit_t *req,
                      const ciel_gpu3d_vert_t *verts,
                      uint32_t *pixels);
extern ciel_scanout_stats_t scanout_stats;
void gfx_scanout_stats(ciel_scanout_stats_t *out);
void gfx_gpu_info(ciel_gpu_info_t *out);
uint32_t gfx_backbuffer_kib(void);
size_t gfx_buffer_bytes(void);
void gfx_display_opts(ciel_display_opts_t *out);
bool gfx_set_display_opts(uint32_t band_mode, uint32_t buf16_mode);
bool gfx_reconfigure_userland(bool active);
void gfx_set_band_y(int band_y);
void gfx_band_begin(int band_y, rect_t clip_rect);
void gfx_band_end(void);
uint32_t gfx_present_band(rect_t area);
bool gfx_apply_display_opts(ciel_display_opts_t *opts);
const boot_framebuffer_t *gfx_boot_display(const boot_info_t *info);
const boot_framebuffer_t *gfx_firmware_mode(void);
bool             gfx_init(int width, int height, const boot_framebuffer_t *display);
bool             gfx_init_auto(void);
void             gfx_shutdown(bool restore_console);
bool             gfx_modes(ciel_display_modes_t *list);

/* Ring-3 display server device ownership */
int  display_dev_acquire(ciel_disp_info_t *out);
int  display_dev_release(bool restore_console);
void display_dev_release_pid(uint32_t pid);
int  display_dev_present(ciel_disp_present_t *req);
int  display_dev_input(ciel_disp_input_t *out);
int  display_dev_resize(ciel_disp_resize_t *req);
int  display_dev_poll_window(ciel_disp_info_t *out);
int  display_dev_sleep(bool off);
int  display_dev_cursor(const ciel_disp_cursor_t *req);
int  display_dev_set_opts(ciel_disp_opts_req_t *req);
bool display_dev_active(void);
uint32_t display_dev_owner(void);
bool display_dev_input_ready(uint32_t pid);
void display_dev_wake(void);
void display_dev_post_event(uint32_t kind, uint32_t pid, uint32_t arg1, int32_t arg2);
void session_request_action(unsigned action);
unsigned session_pending_action(void);
void session_console_handoff(bool enable);
bool session_console_requested(void);
bool             gfx_resize(ciel_display_mode_t mode);
typedef bool (*display_hint_fn)(unsigned *width, unsigned *height);
display_hint_fn guest_display_init(void);
unsigned gfx_fit_status(void);
bool gfx_set_fit(bool enabled);
bool gfx_poll_window(uint64_t now);
const fb_info_t *gfx_info(void);
bool             gfx_active(void);
int              gfx_width(void);
int              gfx_height(void);

/* Presentation */
uint32_t gfx_present(void);
void gfx_poll(void);
bool gfx_uploading(void);
void gfx_stop_scanout(void);
void gfx_display_sleep(bool off);
void gfx_hide_cursor(void);
bool gfx_cursor(int x, int y, cursor_pixel_fn pixel, unsigned w, unsigned h);
void gfx_enable_wc(void);
bool gfx_uses_wc(void);
void gfx_mark_dirty(int x, int y, int w, int h);
void gfx_mark_all_dirty(void);
bool gfx_move_rect(rect_t src, int x, int y);
bool gfx_can_accel(void);
void gfx_begin_preview(rect_t src);
void gfx_end_preview(void);
void gfx_preview_hint(rect_t dst, int grip);
void gfx_solid_hint(rect_t area);

/* Clipping */
void   gfx_clip_push(rect_t r); /* intersected with the current clip */
void   gfx_clip_pop(void);
void   gfx_clip_reset(void);
rect_t gfx_clip_current(void);

/* Primitives */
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

/* Text */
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

/* Rectangle helpers */
static inline rect_t rect_make(int x, int y, int w, int h)
{
    rect_t r = { x, y, w, h };
    return r;
}

static inline bool rect_contains(rect_t r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

rect_t rect_intersect(rect_t a, rect_t b);
unsigned rect_subtract(rect_t area, rect_t cut, rect_t out[4]);
bool   rect_empty(rect_t r);

#endif /* CIEL_GFX_H */
