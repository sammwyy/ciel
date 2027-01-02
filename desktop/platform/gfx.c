#include <ciel/api.h>
#include <ciel/gfx/graphics.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include "../../resources/font_aa.h"

#define CLIP_STACK_DEPTH 16
#define MAX_DIRTY_RECTS 32

static fb_info_t fb;
static bool uses_wc_flag, can_accel_flag;
static unsigned fit_status_val;
static rect_t clip_stack[CLIP_STACK_DEPTH];
static int clip_depth;
static rect_t clip;
static rect_t band_clip;
static bool band_active;
static ciel_disp_rect_t dirty_rects[MAX_DIRTY_RECTS];
static unsigned dirty_count;
static bool dirty_full;
static cursor_pixel_fn cursor_last_fn;
static unsigned cursor_last_w, cursor_last_h;
static int cursor_last_x, cursor_last_y;
static bool cursor_hw_active;
static uint64_t next_window_poll;

static void apply_disp_info(const ciel_disp_info_t *info)
{
    fb.phys = 0;
    fb.back = (uint32_t *)(uintptr_t)info->fb_addr;
    fb.width = (int)info->width;
    fb.height = (int)info->height;
    fb.pitch = (int)info->pitch;
    fb.bpp = (int)info->bpp;
    fb.buf_bpp = info->buf_bpp == 16u ? 16 : 32;
    fb.band_h = (int)info->band_height;
    fb.band_y = 0;
    fb.active = fb.back != NULL && fb.width > 0 && fb.height > 0;
    band_active = false;
    band_clip = rect_make(0, 0, fb.width, fb.height);
    uses_wc_flag = info->uses_wc != 0;
    can_accel_flag = info->can_accel != 0;
    fit_status_val = info->fit_status;
    gfx_clip_reset();
    dirty_count = 0;
    dirty_full = true;
    cursor_hw_active = false;
    cursor_last_fn = NULL;
}

bool gfx_apply_display_opts(ciel_display_opts_t *opts)
{
    if (!opts)
        return false;
    ciel_disp_opts_req_t req;
    memset(&req, 0, sizeof(req));
    req.opts = *opts;
    int r = ciel_disp_set_opts(&req);
    if (req.info.fb_addr)
        apply_disp_info(&req.info);
    *opts = req.opts;
    return r == 0;
}

void gfx_band_begin(int band_y, rect_t clip_rect)
{
    if (fb.band_h <= 0) {
        fb.band_y = 0;
        band_active = false;
        band_clip = rect_make(0, 0, fb.width, fb.height);
        gfx_clip_reset();
        gfx_clip_push(clip_rect);
        return;
    }
    if (band_y < 0) band_y = 0;
    if (band_y >= fb.height) band_y = fb.height - 1;
    fb.band_y = band_y;
    int max_h = MIN(fb.band_h, fb.height - band_y);
    rect_t band_bounds = rect_make(0, band_y, fb.width, max_h);
    band_clip = rect_intersect(clip_rect, band_bounds);
    band_active = true;
    clip_depth = 0;
    clip = band_clip;
}

void gfx_band_end(void)
{
    band_active = false;
    band_clip = rect_make(0, 0, fb.width, fb.height);
    fb.band_y = 0;
    gfx_clip_reset();
}

uint32_t gfx_present_band(rect_t area)
{
    if (!fb.active || rect_empty(area))
        return 0;
    rect_t r = rect_intersect(area, rect_make(0, 0, fb.width, fb.height));
    if (rect_empty(r))
        return 0;
    ciel_disp_rect_t dr = { r.x, r.y, r.w, r.h };
    ciel_disp_present_t req = {
        .rects_addr = (uint32_t)(uintptr_t)&dr,
        .count = 1u,
        .full = 0u,
        .present_ms = 0u,
        .band_y = fb.band_y
    };
    ciel_disp_present(&req);
    dirty_full = false;
    dirty_count = 0;
    return (uint32_t)r.w * (uint32_t)r.h;
}

bool r3_gfx_acquire(void)
{
    ciel_disp_info_t info;
    if (ciel_disp_acquire(&info) < 0)
        return false;
    apply_disp_info(&info);
    return fb.active;
}

void r3_gfx_release(bool restore_console)
{
    if (fb.active) {
        ciel_disp_release(restore_console ? 1 : 0);
        fb = (fb_info_t){0};
    }
}

bool gfx_resize(ciel_display_mode_t mode)
{
    ciel_disp_resize_t req;
    memset(&req, 0, sizeof(req));
    req.mode = mode;
    int r = ciel_disp_resize(&req);
    if (req.info.fb_addr)
        apply_disp_info(&req.info);
    return r == 0;
}

bool gfx_set_fit(bool enabled)
{
    if (!enabled)
        return true;
    ciel_disp_resize_t req;
    memset(&req, 0, sizeof(req));
    int r = ciel_disp_resize(&req);
    if (req.info.fb_addr)
        apply_disp_info(&req.info);
    return r == 0;
}

unsigned gfx_fit_status(void)
{
    int st = ciel_ioctl(0, CIEL_IOCTL_DISPLAY_FIT, 0);
    return st >= 0 ? (unsigned)st : fit_status_val;
}

bool gfx_poll_window(uint64_t now)
{
    if (now && now < next_window_poll)
        return false;
    next_window_poll = now + 250;
    ciel_disp_info_t info;
    if (ciel_disp_poll_window(&info) == 1) {
        apply_disp_info(&info);
        return true;
    }
    return false;
}

const fb_info_t *gfx_info(void) { return &fb; }
bool gfx_active(void) { return fb.active; }
int gfx_width(void) { return fb.width; }
int gfx_height(void) { return fb.height; }
bool gfx_uses_wc(void) { return uses_wc_flag; }
bool gfx_can_accel(void) { return can_accel_flag; }
void gfx_poll(void) {}
bool gfx_uploading(void) { return false; }
void gfx_begin_preview(rect_t src) { (void)src; }
void gfx_end_preview(void) {}
void gfx_preview_hint(rect_t dst, int grip) { (void)dst; (void)grip; }
void gfx_solid_hint(rect_t area) { (void)area; }

void gfx_display_sleep(bool off)
{
    ciel_disp_sleep(off ? 1 : 0);
}

void gfx_hide_cursor(void)
{
    cursor_hw_active = false;
    cursor_last_fn = NULL;
    ciel_disp_cursor_t req = {0};
    req.hide = 1;
    ciel_disp_cursor(&req);
}

bool gfx_cursor(int x, int y, cursor_pixel_fn pixel, unsigned w, unsigned h)
{
    if (!pixel || !w || !h || w > 32 || h > 32) {
        gfx_hide_cursor();
        return true;
    }
    bool same_shape = cursor_hw_active && pixel == cursor_last_fn &&
                      w == cursor_last_w && h == cursor_last_h;
    if (same_shape && x == cursor_last_x && y == cursor_last_y)
        return true;
    ciel_disp_cursor_t req = {
        .x = x, .y = y, .w = w, .h = h,
        .pixels_addr = 0, .hide = 0
    };
    if (!same_shape) {
        static uint32_t pixels[32 * 32];
        for (unsigned py = 0; py < h; py++)
            for (unsigned px = 0; px < w; px++)
                pixels[py * w + px] = pixel(px, py);
        req.pixels_addr = (uint32_t)(uintptr_t)pixels;
    }
    bool ok = ciel_disp_cursor(&req) == 0;
    cursor_hw_active = ok;
    if (ok) {
        cursor_last_fn = pixel;
        cursor_last_w = w;
        cursor_last_h = h;
        cursor_last_x = x;
        cursor_last_y = y;
    } else {
        cursor_last_fn = NULL;
    }
    return ok;
}

void gfx_mark_dirty(int x, int y, int w, int h)
{
    if (!fb.active || dirty_full)
        return;
    rect_t r = rect_intersect(rect_make(x, y, w, h), rect_make(0, 0, fb.width, fb.height));
    if (rect_empty(r))
        return;
    if (dirty_count >= MAX_DIRTY_RECTS) {
        dirty_full = true;
        dirty_count = 0;
        return;
    }
    dirty_rects[dirty_count++] = (ciel_disp_rect_t){ r.x, r.y, r.w, r.h };
}

void gfx_mark_all_dirty(void)
{
    dirty_full = true;
    dirty_count = 0;
}

uint32_t gfx_present(void)
{
    if (!fb.active || (!dirty_full && !dirty_count))
        return 0;
    ciel_disp_present_t req = {
        .rects_addr = dirty_full ? 0u : (uint32_t)(uintptr_t)dirty_rects,
        .count = dirty_full ? 0u : dirty_count,
        .full = dirty_full ? 1u : 0u,
        .present_ms = 0,
        .band_y = fb.band_y
    };
    uint32_t pixels = 0;
    if (dirty_full)
        pixels = (uint32_t)fb.width * (uint32_t)fb.height;
    else
        for (unsigned i = 0; i < dirty_count; i++)
            pixels += (uint32_t)dirty_rects[i].w * (uint32_t)dirty_rects[i].h;
    ciel_disp_present(&req);
    dirty_full = false;
    dirty_count = 0;
    return pixels;
}

bool gfx_move_rect(rect_t src, int x, int y)
{
    if (!fb.active || fb.band_h > 0 || rect_empty(src))
        return false;
    rect_t screen = rect_make(0, 0, fb.width, fb.height);
    rect_t dst = rect_intersect(rect_make(x, y, src.w, src.h), screen);
    if (rect_empty(dst))
        return false;
    int sx = src.x + (dst.x - x);
    int sy = src.y + (dst.y - y);
    if (sx < 0 || sy < 0 || sx + dst.w > fb.width || sy + dst.h > fb.height)
        return false;
    size_t bpp_bytes = fb.buf_bpp == 16 ? sizeof(uint16_t) : sizeof(uint32_t);
    uint8_t *base = (uint8_t *)fb.back;
    size_t stride = (size_t)fb.width * bpp_bytes;
    if (dst.y < sy || (dst.y == sy && dst.x < sx)) {
        for (int row = 0; row < dst.h; row++)
            memmove(base + (size_t)(dst.y + row) * stride + (size_t)dst.x * bpp_bytes,
                    base + (size_t)(sy + row) * stride + (size_t)sx * bpp_bytes,
                    (size_t)dst.w * bpp_bytes);
    } else {
        for (int row = dst.h - 1; row >= 0; row--)
            memmove(base + (size_t)(dst.y + row) * stride + (size_t)dst.x * bpp_bytes,
                    base + (size_t)(sy + row) * stride + (size_t)sx * bpp_bytes,
                    (size_t)dst.w * bpp_bytes);
    }
    gfx_mark_dirty(dst.x, dst.y, dst.w, dst.h);
    return true;
}

void gfx_clip_reset(void)
{
    clip_depth = 0;
    clip = band_active ? band_clip : rect_make(0, 0, fb.width, fb.height);
}

void gfx_clip_push(rect_t r)
{
    if (clip_depth >= CLIP_STACK_DEPTH)
        return;
    clip_stack[clip_depth++] = clip;
    clip = rect_intersect(clip, r);
}

void gfx_clip_pop(void)
{
    if (clip_depth > 0)
        clip = clip_stack[--clip_depth];
}

rect_t gfx_clip_current(void) { return clip; }

static inline uint32_t blend_rgb(uint32_t a, uint32_t b, unsigned t)
{
    unsigned rb = ((a & 0xff00ffu) * (256u - t) + (b & 0xff00ffu) * t + 0x800080u) >> 8;
    unsigned g = ((a & 0x00ff00u) * (256u - t) + (b & 0x00ff00u) * t + 0x008000u) >> 8;
    return (rb & 0xff00ffu) | (g & 0x00ff00u);
}

void gfx_pixel(int x, int y, color_t color)
{
    if (!fb.active || !rect_contains(clip, x, y))
        return;
    fb_write_px(&fb, x, y, color);
    gfx_mark_dirty(x, y, 1, 1);
}

void gfx_blend_pixel(int x, int y, color_t color, uint8_t alpha)
{
    if (!fb.active || !alpha || !rect_contains(clip, x, y))
        return;
    if (alpha == 255)
        fb_write_px(&fb, x, y, color);
    else
        fb_write_px(&fb, x, y, blend_rgb(fb_read_px(&fb, x, y), color, (unsigned)alpha + (alpha >> 7)));
    gfx_mark_dirty(x, y, 1, 1);
}

static inline void fill32(uint32_t *dst, uint32_t color, size_t count)
{
#ifdef __i386__
    __asm__ volatile("cld; rep stosl"
                     : "+D"(dst), "+c"(count)
                     : "a"(color)
                     : "memory");
#else
    for (size_t i = 0; i < count; i++)
        dst[i] = color;
#endif
}

static inline void fill16(uint16_t *dst, uint16_t color, size_t count)
{
#ifdef __i386__
    if (count && ((uintptr_t)dst & 2u)) {
        *dst++ = color;
        count--;
    }
    size_t pairs = count >> 1;
    if (pairs) {
        uint32_t pair = ((uint32_t)color << 16) | color;
        __asm__ volatile("cld; rep stosl"
                         : "+D"(dst), "+c"(pairs)
                         : "a"(pair)
                         : "memory");
    }
    if (count & 1u)
        *dst = color;
#else
    for (size_t i = 0; i < count; i++)
        dst[i] = color;
#endif
}

void gfx_fill_rect(int x, int y, int w, int h, color_t color)
{
    if (!fb.active)
        return;
    rect_t r = rect_intersect(rect_make(x, y, w, h), clip);
    if (rect_empty(r))
        return;
    if (fb.buf_bpp == 16) {
        uint16_t c16 = rgb565(color);
        for (int row = r.y; row < r.y + r.h; row++) {
            uint16_t *p = (uint16_t *)fb.back + fb_row_index(&fb, row) * fb.width + r.x;
            fill16(p, c16, (size_t)r.w);
        }
    } else {
        for (int row = r.y; row < r.y + r.h; row++) {
            uint32_t *p = fb.back + fb_row_index(&fb, row) * fb.width + r.x;
            fill32(p, color, (size_t)r.w);
        }
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

void gfx_clear(color_t color) { gfx_fill_rect(0, 0, fb.width, fb.height, color); }
void gfx_hline(int x, int y, int w, color_t color) { gfx_fill_rect(x, y, w, 1, color); }
void gfx_vline(int x, int y, int h, color_t color) { gfx_fill_rect(x, y, 1, h, color); }

void gfx_rect(int x, int y, int w, int h, color_t color)
{
    if (w <= 0 || h <= 0)
        return;
    gfx_hline(x, y, w, color);
    gfx_hline(x, y + h - 1, w, color);
    gfx_vline(x, y, h, color);
    gfx_vline(x + w - 1, y, h, color);
}

void gfx_gradient_v(int x, int y, int w, int h, color_t top, color_t bottom)
{
    rect_t area = rect_intersect(rect_make(x, y, w, h), clip);
    if (!fb.active || rect_empty(area))
        return;
    int r0 = (int)RGB_R(top), g0 = (int)RGB_G(top), b0 = (int)RGB_B(top);
    int r1 = (int)RGB_R(bottom), g1 = (int)RGB_G(bottom), b1 = (int)RGB_B(bottom);
    for (int py = area.y; py < area.y + area.h; py++) {
        int i = py - y;
        color_t color = RGB(r0 + (r1 - r0) * i / h,
                            g0 + (g1 - g0) * i / h,
                            b0 + (b1 - b0) * i / h);
        size_t off = fb_row_index(&fb, py) * fb.width + area.x;
        if (fb.buf_bpp == 16) {
            uint16_t c16 = rgb565(color);
            uint16_t *row = (uint16_t *)fb.back + off;
            for (int j = 0; j < area.w; j++)
                row[j] = c16;
        } else {
            color_t *row = fb.back + off;
            for (int j = 0; j < area.w; j++)
                row[j] = color;
        }
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
}

void gfx_bevel(int x, int y, int w, int h, color_t light, color_t dark)
{
    if (w <= 0 || h <= 0)
        return;
    gfx_hline(x, y, w, light);
    gfx_vline(x, y, h, light);
    gfx_hline(x, y + h - 1, w, dark);
    gfx_vline(x + w - 1, y, h, dark);
}

void gfx_blend_rect(int x, int y, int w, int h, color_t color, uint8_t alpha)
{
    if (!fb.active)
        return;
    rect_t r = rect_intersect(rect_make(x, y, w, h), clip);
    if (rect_empty(r))
        return;
    unsigned t = (unsigned)alpha + (alpha >> 7);
    if (fb.buf_bpp == 16) {
        for (int row = r.y; row < r.y + r.h; row++) {
            uint16_t *p = (uint16_t *)fb.back + fb_row_index(&fb, row) * fb.width + r.x;
            for (int col = 0; col < r.w; col++)
                p[col] = rgb565(blend_rgb(rgb565_to_888(p[col]), color, t));
        }
    } else {
        for (int row = r.y; row < r.y + r.h; row++) {
            uint32_t *p = fb.back + fb_row_index(&fb, row) * fb.width + r.x;
            for (int col = 0; col < r.w; col++)
                p[col] = blend_rgb(p[col], color, t);
        }
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

void gfx_drop_shadow(rect_t r, int spread, uint8_t alpha)
{
    if (spread < 1)
        return;
    if (spread > 6)
        spread = 6;
    for (int i = spread; i >= 1; i--) {
        uint8_t a = (uint8_t)((unsigned)alpha * (unsigned)(spread + 1 - i) / (unsigned)(spread * 2));
        if (a)
            gfx_blend_rect(r.x - i + 2, r.y + i + 2, r.w + i * 2 - 2, r.h + 2, 0x05080f, a);
    }
}

void gfx_fill_circle(int cx, int cy, int radius, color_t color)
{
    if (radius <= 0)
        return;
    int r2 = radius * radius;
    int outer2 = (radius + 1) * (radius + 1);
    for (int dy = -radius - 1; dy <= radius + 1; dy++) {
        for (int dx = -radius - 1; dx <= radius + 1; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2)
                gfx_pixel(cx + dx, cy + dy, color);
            else if (d2 < outer2)
                gfx_blend_pixel(cx + dx, cy + dy, color,
                                (uint8_t)(255 * (outer2 - d2) / (outer2 - r2)));
        }
    }
}

void gfx_blit_opaque(int x, int y, const uint32_t *pixels, int width, int height)
{
    if (!fb.active || !pixels || width <= 0 || height <= 0)
        return;
    rect_t r = rect_intersect(rect_make(x, y, width, height), clip);
    if (rect_empty(r))
        return;
    if (fb.buf_bpp == 16) {
        for (int py = r.y; py < r.y + r.h; py++) {
            uint16_t *dst = (uint16_t *)fb.back + fb_row_index(&fb, py) * fb.width + r.x;
            const uint32_t *src = pixels + (size_t)(py - y) * width + r.x - x;
            for (int col = 0; col < r.w; col++)
                dst[col] = rgb565(src[col]);
        }
    } else {
        for (int py = r.y; py < r.y + r.h; py++)
            memcpy(fb.back + fb_row_index(&fb, py) * fb.width + r.x,
                   pixels + (size_t)(py - y) * width + r.x - x,
                   (size_t)r.w * sizeof(uint32_t));
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

void gfx_cover_image(rect_t dst, const uint32_t *pixels, unsigned width, unsigned height)
{
    rect_t r = rect_intersect(dst, clip);
    if (!fb.active || !pixels || !width || !height || rect_empty(r))
        return;
    unsigned step = MIN((width << 16) / (unsigned)dst.w, (height << 16) / (unsigned)dst.h);
    unsigned x0 = ((width << 16) - step * (unsigned)dst.w) / 2 + step * (unsigned)(r.x - dst.x);
    unsigned v = ((height << 16) - step * (unsigned)dst.h) / 2 + step * (unsigned)(r.y - dst.y);
    for (int y = r.y; y < r.y + r.h; y++, v += step) {
        const uint32_t *a = pixels + (v >> 16) * width;
        const uint32_t *b = (v >> 16) + 1 < height ? a + width : a;
        size_t off = fb_row_index(&fb, y) * fb.width + r.x;
        unsigned u = x0;
        if (fb.buf_bpp == 16) {
            uint16_t *out = (uint16_t *)fb.back + off;
            for (int x = 0; x < r.w; x++, u += step) {
                unsigned i = u >> 16, j = MIN(i + 1, width - 1), t = (u >> 8) & 255;
                out[x] = rgb565(blend_rgb(blend_rgb(a[i], a[j], t), blend_rgb(b[i], b[j], t), (v >> 8) & 255));
            }
        } else {
            uint32_t *out = fb.back + off;
            for (int x = 0; x < r.w; x++, u += step) {
                unsigned i = u >> 16, j = MIN(i + 1, width - 1), t = (u >> 8) & 255;
                out[x] = blend_rgb(blend_rgb(a[i], a[j], t), blend_rgb(b[i], b[j], t), (v >> 8) & 255);
            }
        }
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

void gfx_blit_image(rect_t dst, const uint32_t *pixels, int width, int height)
{
    if (!fb.active || !pixels || width <= 0 || height <= 0 || dst.w <= 0 || dst.h <= 0)
        return;
    rect_t r = rect_intersect(dst, clip);
    if (rect_empty(r))
        return;
    for (int y = r.y; y < r.y + r.h; y++) {
        int sy = (int)(((int64_t)(y - dst.y) * height) / dst.h);
        if (sy >= height)
            sy = height - 1;
        for (int x = r.x; x < r.x + r.w; x++) {
            int sx = (int)(((int64_t)(x - dst.x) * width) / dst.w);
            if (sx >= width)
                sx = width - 1;
            uint32_t source = pixels[(size_t)sy * width + sx];
            uint32_t alpha = source >> 24;
            if (alpha == 255)
                fb_write_px(&fb, x, y, source & 0x00ffffffu);
            else if (alpha)
                fb_write_px(&fb, x, y, blend_rgb(fb_read_px(&fb, x, y), source & 0x00ffffffu, alpha + (alpha >> 7)));
        }
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

static uint8_t next_latin1(const char **sp, size_t *rem)
{
    const uint8_t *p = (const uint8_t *)*sp;
    uint8_t b0 = *p++;
    if (rem)
        (*rem)--;
    if ((b0 & 0xfeu) == 0xc2u && (!rem || *rem) && (*p & 0xc0u) == 0x80u) {
        uint8_t b1 = *p++;
        if (rem)
            (*rem)--;
        *sp = (const char *)p;
        return (uint8_t)(((b0 & 0x03u) << 6) | (b1 & 0x3fu));
    }
    *sp = (const char *)p;
    return b0;
}

static int draw_aa_glyph(const font_aa_face_t *face, int x, int y, uint8_t code,
                         color_t fg, unsigned opacity, bool dirty)
{
    const font_aa_glyph_t *g = &face->glyphs[code];
    if (!fb.active || !g->width || !g->height)
        return g->advance;
    int gx = x + g->xoff, gy = y + g->yoff;
    rect_t r = rect_intersect(rect_make(gx, gy, g->width, g->height), clip);
    if (rect_empty(r))
        return g->advance;
    const uint8_t *src = face->pixels + g->offset;
    for (int row = r.y; row < r.y + r.h; row++) {
        size_t roff = fb_row_index(&fb, row) * fb.width;
        unsigned base = (unsigned)(row - gy) * g->width;
        if (fb.buf_bpp == 16) {
            uint16_t *p16 = (uint16_t *)fb.back + roff;
            uint16_t fg16 = rgb565(fg);
            for (int col = r.x; col < r.x + r.w; col++) {
                unsigned idx = base + (unsigned)(col - gx);
                uint8_t byte = src[idx >> 1];
                unsigned a = (idx & 1u) ? (byte & 0x0fu) : (byte >> 4);
                if (!a)
                    continue;
                if (a == 15u && opacity >= 256u)
                    p16[col] = fg16;
                else
                    p16[col] = rgb565(blend_rgb(rgb565_to_888(p16[col]), fg, (a * opacity + 7u) / 15u));
            }
        } else {
            uint32_t *p = fb.back + roff;
            for (int col = r.x; col < r.x + r.w; col++) {
                unsigned idx = base + (unsigned)(col - gx);
                uint8_t byte = src[idx >> 1];
                unsigned a = (idx & 1u) ? (byte & 0x0fu) : (byte >> 4);
                if (!a)
                    continue;
                if (a == 15u && opacity >= 256u)
                    p[col] = fg;
                else
                    p[col] = blend_rgb(p[col], fg, (a * opacity + 7u) / 15u);
            }
        }
    }
    if (dirty)
        gfx_mark_dirty(r.x, r.y, r.w, r.h);
    return g->advance;
}

static void draw_aa_run(const font_aa_face_t *face, int x, int y, const char *s,
                        size_t limit, bool bounded, color_t fg, unsigned opacity)
{
    if (!fb.active || !s || !opacity)
        return;
    int start = x;
    size_t rem = limit;
    while (*s && (!bounded || rem)) {
        uint8_t code = next_latin1(&s, bounded ? &rem : NULL);
        x += draw_aa_glyph(face, x, y, code, fg, opacity, false);
    }
    if (x > start) {
        rect_t r = rect_intersect(rect_make(start - 2, y, x - start + 4, face->height), clip);
        if (!rect_empty(r))
            gfx_mark_dirty(r.x, r.y, r.w, r.h);
    }
}

static int measure_aa_run(const font_aa_face_t *face, const char *s,
                          size_t limit, bool bounded)
{
    if (!s)
        return 0;
    int w = 0;
    size_t rem = limit;
    while (*s && (!bounded || rem)) {
        uint8_t code = next_latin1(&s, bounded ? &rem : NULL);
        w += face->glyphs[code].advance;
    }
    return w;
}

void gfx_char(int x, int y, char c, color_t fg)
{
    draw_aa_glyph(&font_aa_mono, x, y, (uint8_t)c, fg, 256u, true);
}

void gfx_char_bg(int x, int y, char c, color_t fg, color_t bg)
{
    gfx_fill_rect(x, y, FONT_W, FONT_H, bg);
    draw_aa_glyph(&font_aa_mono, x, y, (uint8_t)c, fg, 256u, true);
}

void gfx_text(int x, int y, const char *s, color_t fg)
{
    draw_aa_run(&font_aa_ui, x, y, s, 0, false, fg, 256u);
}

void gfx_text_alpha(int x, int y, const char *s, color_t fg, uint8_t alpha)
{
    draw_aa_run(&font_aa_ui, x, y, s, 0, false, fg, (unsigned)alpha + (alpha >> 7));
}

void gfx_text_bg(int x, int y, const char *s, color_t fg, color_t bg)
{
    if (!s)
        return;
    gfx_fill_rect(x, y, gfx_text_width(s), FONT_H, bg);
    gfx_text(x, y, s, fg);
}

void gfx_text_n(int x, int y, const char *s, size_t n, color_t fg)
{
    draw_aa_run(&font_aa_ui, x, y, s, n, true, fg, 256u);
}

void gfx_text_n_alpha(int x, int y, const char *s, size_t n, color_t fg, uint8_t alpha)
{
    draw_aa_run(&font_aa_ui, x, y, s, n, true, fg, (unsigned)alpha + (alpha >> 7));
}

void gfx_text_bold(int x, int y, const char *s, color_t fg)
{
    draw_aa_run(&font_aa_ui_bold, x, y, s, 0, false, fg, 256u);
}

void gfx_text_bold_alpha(int x, int y, const char *s, color_t fg, uint8_t alpha)
{
    draw_aa_run(&font_aa_ui_bold, x, y, s, 0, false, fg, (unsigned)alpha + (alpha >> 7));
}

void gfx_text_mono(int x, int y, const char *s, color_t fg)
{
    draw_aa_run(&font_aa_mono, x, y, s, 0, false, fg, 256u);
}

int gfx_text_width(const char *s) { return measure_aa_run(&font_aa_ui, s, 0, false); }
int gfx_text_width_n(const char *s, size_t n) { return measure_aa_run(&font_aa_ui, s, n, true); }
int gfx_text_bold_width(const char *s) { return measure_aa_run(&font_aa_ui_bold, s, 0, false); }

unsigned rect_subtract(rect_t a, rect_t b, rect_t out[4])
{
    rect_t c = rect_intersect(a, b);
    if (rect_empty(c)) {
        out[0] = a;
        return rect_empty(a) ? 0 : 1;
    }
    unsigned n = 0;
    if (c.y > a.y)
        out[n++] = rect_make(a.x, a.y, a.w, c.y - a.y);
    if (c.y + c.h < a.y + a.h)
        out[n++] = rect_make(a.x, c.y + c.h, a.w, (a.y + a.h) - (c.y + c.h));
    if (c.x > a.x)
        out[n++] = rect_make(a.x, c.y, c.x - a.x, c.h);
    if (c.x + c.w < a.x + a.w)
        out[n++] = rect_make(c.x + c.w, c.y, (a.x + a.w) - (c.x + c.w), c.h);
    return n;
}
