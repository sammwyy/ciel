#include "internal.h"
#include <ciel/core/bus.h>
#include <ciel/fs/path.h>
#include <ciel/mm/heap.h>
#include <ciel/sched/parallel.h>

static desktop_wallpaper_mode_t wallpaper_mode = DESKTOP_WALLPAPER_DEFAULT;
static ciel_wallpaper_t *picture;

/* Wallpaper */

/* Quarter-wave sine table: index 0..64 maps 0..pi/2, values in 0..1024. */
static const int16_t sin_quarter[65] = {
       0,   25,   50,   75,  100,  125,  150,  175,
     200,  224,  249,  273,  297,  321,  345,  368,
     392,  415,  438,  460,  483,  505,  526,  548,
     569,  590,  610,  630,  649,  669,  687,  706,
     724,  741,  758,  775,  791,  806,  822,  836,
     850,  864,  877,  890,  902,  913,  924,  935,
     945,  954,  963,  971,  978,  985,  992,  998,
    1003, 1008, 1012, 1015, 1018, 1020, 1022, 1023,
    1024,
};

/* Smoothly interpolated sine: angle in 0..4095 (full circle), output -1024..1024. */
static int sin_lut_fine(int angle12)
{
    angle12 &= 4095;
    int quad = angle12 >> 10;
    int pos = angle12 & 1023;
    if (quad & 1)
        pos = 1024 - pos;
    int idx = pos >> 4;
    int frac = pos & 15;
    int v0 = sin_quarter[idx];
    int v1 = idx < 64 ? sin_quarter[idx + 1] : v0;
    int val = v0 + (((v1 - v0) * frac) >> 4);
    return (quad & 2) ? -val : val;
}

static uint32_t isqrt_u32(uint32_t v)
{
    uint32_t res = 0, bit = 1u << 30;
    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static void blend_px(int x, int y, color_t color, uint8_t alpha)
{
    if (!alpha || !rect_contains(gfx_clip_current(), x, y))
        return;
    const fb_info_t *fb = gfx_info();
    uint32_t *p = fb->back + (size_t)y * fb->width + x;
    uint32_t d = *p;
    uint32_t nr = (RGB_R(color) * alpha + RGB_R(d) * (255 - alpha)) / 255;
    uint32_t ng = (RGB_G(color) * alpha + RGB_G(d) * (255 - alpha)) / 255;
    uint32_t nb = (RGB_B(color) * alpha + RGB_B(d) * (255 - alpha)) / 255;
    *p = RGB(nr, ng, nb);
}

/* Crisp anti-aliased light sans-serif "Ciel" wordmark beside the swallow. */
static void draw_wordmark_ring(int cx, int cy, int r8, int thick8,
                               int gap_x, int gap_y0, int gap_y1,
                               color_t color, int opacity)
{
    int rad = (r8 + thick8) / 8 + 2;
    for (int dy = -rad; dy <= rad; dy++) {
        for (int dx = -rad; dx <= rad; dx++) {
            if (gap_x && dx > gap_x && dy >= gap_y0 && dy <= gap_y1)
                continue;
            int dist8 = (int)isqrt_u32((uint32_t)((dx * 8) * (dx * 8) +
                                                  (dy * 8) * (dy * 8)));
            int diff = dist8 - r8;
            if (diff < 0)
                diff = -diff;
            int cov = thick8 + 4 - diff;
            if (cov > 0) {
                if (cov > 8)
                    cov = 8;
                blend_px(cx + dx, cy + dy, color,
                         (uint8_t)(cov * opacity / 8));
            }
        }
    }
}

static void draw_wordmark_bar(int x0, int y0, int w, int h, color_t color,
                              int opacity)
{
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            blend_px(x, y, color, (uint8_t)opacity);
}

void shell_draw_logo(int bx, int by)
{
    rect_t logo_area = rect_make(bx, by, 146, 62);
    if (rect_empty(rect_intersect(logo_area, gfx_clip_current())))
        return;

    widget_icon_name(bx, by + 4, 48, "ciel_white");

    color_t ink = RGB(0xf0, 0xf6, 0xff);
    int op = 230;
    int ox = bx + 58;
    int base = by + 44;

    /* 'C' */
    draw_wordmark_ring(ox + 12, base - 13, 96, 8, 5, -7, 7, ink, op);
    /* 'i' */
    draw_wordmark_bar(ox + 29, base - 19, 2, 19, ink, op);
    draw_wordmark_ring(ox + 30, base - 24, 4, 8, 0, 0, 0, ink, op);
    /* 'e' */
    draw_wordmark_ring(ox + 45, base - 9, 64, 8, 3, 2, 7, ink, op);
    draw_wordmark_bar(ox + 38, base - 10, 13, 2, ink, op);
    /* 'l' */
    draw_wordmark_bar(ox + 58, base - 27, 2, 27, ink, op);

    rect_t dirty = rect_intersect(logo_area, gfx_clip_current());
    if (!rect_empty(dirty))
        gfx_mark_dirty(dirty.x, dirty.y, dirty.w, dirty.h);
}

typedef struct {
    const fb_info_t *fb;
    const desktop_palette_t *palette;
    rect_t space, area;
    int stripe;
} wallpaper_job_t;

static int shade(int top, int bottom, int v)
{
    return top + (bottom - top) * v / 256;
}

static void draw_stripe(const void *context, unsigned index)
{
    const wallpaper_job_t *job = context;
    const fb_info_t *fb = job->fb;
    const desktop_palette_t *p = job->palette;
    rect_t area = job->area, space = job->space;
    int offset = index * job->stripe;
    area.x += offset;
    area.w = MIN(job->stripe, area.w - offset);

    /* Four-corner gradient with sub-pixel anti-aliased silk
     * ribbon waves and translucent satin veils, computed directly over the
     * clipped damage rect in integer arithmetic (zero heap allocation). */
    int w = space.w, h = space.h;
    int wave1[64], wave2[64], wave3[64], wave4[64];
    int16_t thick1[64], thick2[64];
    uint8_t horizontal[64];

    for (int x0 = area.x; x0 < area.x + area.w; x0 += 64) {
        int cw = MIN(64, area.x + area.w - x0);
        for (int i = 0; i < cw; i++) {
            int x = x0 + i;
            int t = (x * 4096) / w;
            horizontal[i] = t >> 4;
            /* Sub-pixel Y positions in 1/16 px units with smooth 12-bit sine */
            int s1 = sin_lut_fine(-608 + (t * 238) / 256);
            int s2 = sin_lut_fine(352 + (t * 176) / 256);
            int s3 = sin_lut_fine(-192 + (t * 212) / 256);
            int s4 = sin_lut_fine(96 + (t * 196) / 256);
            wave1[i] = (778 * h / 1000) * 16 + s1 * 116 * h / 64000;
            wave2[i] = (822 * h / 1000) * 16 + s2 * 76 * h / 64000;
            wave3[i] = (792 * h / 1000) * 16 + s3 * 98 * h / 64000;
            wave4[i] = (892 * h / 1000) * 16 + s4 * 62 * h / 64000;
            int b1 = 76 + (sin_lut_fine((t * 180) / 256) * 34) / 1024;
            int b2 = 52 + (sin_lut_fine(1024 + (t * 140) / 256) * 24) / 1024;
            thick1[i] = (int16_t)(CLAMP(b1, 36, 128) * 16);
            thick2[i] = (int16_t)(CLAMP(b2, 26, 96) * 16);
        }

        for (int y = area.y; y < area.y + area.h; y++) {
            uint32_t *row = fb->back + (size_t)y * fb->width + x0;
            int y16 = y << 4;
            int ty = (y * 256) / h;
            /* Ease into the lighter horizon across the lower half. */
            int ty2 = (ty * ty) >> 8;
            int v = (ty * 3 + ty2 * 5) >> 3;
            int lr = shade(RGB_R(p->sky_left), RGB_R(p->horizon_left), v);
            int lg = shade(RGB_G(p->sky_left), RGB_G(p->horizon_left), v);
            int lb = shade(RGB_B(p->sky_left), RGB_B(p->horizon_left), v);
            int rr = shade(RGB_R(p->sky_right), RGB_R(p->horizon_right), v);
            int rg = shade(RGB_G(p->sky_right), RGB_G(p->horizon_right), v);
            int rb = shade(RGB_B(p->sky_right), RGB_B(p->horizon_right), v);

            for (int i = 0; i < cw; i++) {
                int tx = horizontal[i];
                int r = lr + ((rr - lr) * tx) / 256;
                int g = lg + ((rg - lg) * tx) / 256;
                int b = lb + ((rb - lb) * tx) / 256;

                int glow = 0;

                /* Wave 1: broad sweeping satin ribbon + smooth white filament */
                int d1 = y16 - wave1[i];
                int ad1 = d1 < 0 ? -d1 : d1;
                int th1 = thick1[i];
                if (ad1 < th1) {
                    int f = (th1 - ad1) >> 4;
                    int tb = th1 >> 4;
                    glow += (f * f * (d1 >= 0 ? 112 : 42)) / (tb * tb);
                }
                if (ad1 < 28) {
                    int f = 28 - ad1;
                    glow += (f * f * 155) / (28 * 28);
                }

                /* Wave 2: crossing lower silk ribbon + crisp specular edge */
                int d2 = y16 - wave2[i];
                int ad2 = d2 < 0 ? -d2 : d2;
                int th2 = thick2[i];
                if (ad2 < th2) {
                    int f = (th2 - ad2) >> 4;
                    int tb = th2 >> 4;
                    glow += (f * f * (d2 <= 0 ? 86 : 34)) / (tb * tb);
                }
                if (ad2 < 24) {
                    int f = 24 - ad2;
                    glow += (f * f * 135) / (24 * 24);
                }

                /* Wave 3: delicate secondary satin fold nested between ribbons */
                int d3 = y16 - wave3[i];
                int ad3 = d3 < 0 ? -d3 : d3;
                if (ad3 < 640) {
                    int f = (640 - ad3) >> 4;
                    glow += (f * f * 58) / (40 * 40);
                }

                /* Wave 4: soft atmospheric ice-blue glow along lower horizon */
                int d4 = y16 - wave4[i];
                int ad4 = d4 < 0 ? -d4 : d4;
                if (ad4 < 1440) {
                    int f = (1440 - ad4) >> 4;
                    glow += (f * f * 56) / (90 * 90);
                }

                if (glow > 0) {
                    if (glow > 235)
                        glow = 235;
                    r += ((245 - r) * glow) >> 8;
                    g += ((250 - g) * glow) >> 8;
                    b += ((255 - b) * glow) >> 8;
                }
                row[i] = RGB(r, g, b);
            }
        }
    }
}

void shell_draw_wallpaper_art(rect_t space)
{
    rect_t area = rect_intersect(space, gfx_clip_current());
    if (rect_empty(area) || space.w <= 0 || space.h <= 0)
        return;
    unsigned helpers = MIN(3, area.w * area.h / 65536);
    int stripe = helpers ? 64 : area.w;
    wallpaper_job_t job = {gfx_info(), desktop_colors, space, area, stripe};
    parallel_for((area.w + stripe - 1) / stripe, helpers, draw_stripe, &job);
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
    if (space.w >= 274 && space.h >= 172)
        shell_draw_logo(space.w - 154, space.h - 92);
}

static void draw_aurora(rect_t space)
{
    rect_t area = rect_intersect(space, gfx_clip_current());
    if (rect_empty(area) || space.w <= 0 || space.h <= 0)
        return;
    const fb_info_t *fb = gfx_info();
    int w = space.w, h = space.h;
    for (int y = area.y; y < area.y + area.h; y++) {
        uint32_t *row = fb->back + (size_t)y * fb->width;
        int ty = (y * 256) / h;
        int br = shade(8, 22, ty), bg = shade(14, 34, ty), bb = shade(34, 62, ty);
        for (int x = area.x; x < area.x + area.w; x++) {
            int tx = (x * 4096) / w;
            int s1 = sin_lut_fine(tx + (y * 2)) * 55 / 1024;
            int s2 = sin_lut_fine(1200 + (tx * 3) / 2 - y) * 42 / 1024;
            int band1 = (h * 38 / 100) + s1;
            int band2 = (h * 54 / 100) + s2;
            int d1 = y - band1; if (d1 < 0) d1 = -d1;
            int d2 = y - band2; if (d2 < 0) d2 = -d2;
            int r = br, g = bg, b = bb;
            if (d1 < 110) {
                int f = (110 - d1) * (110 - d1) / 85;
                if (f > 180) f = 180;
                r += (36 * f) >> 8;
                g += (210 * f) >> 8;
                b += (165 * f) >> 8;
            }
            if (d2 < 95) {
                int f = (95 - d2) * (95 - d2) / 72;
                if (f > 160) f = 160;
                r += (130 * f) >> 8;
                g += (80 * f) >> 8;
                b += (215 * f) >> 8;
            }
            /* Subtle deterministic starfield in upper sky */
            if (y < h * 55 / 100) {
                uint32_t hsh = (uint32_t)(x * 374761393u + y * 668265263u);
                hsh = (hsh ^ (hsh >> 13)) * 1274126177u;
                if ((hsh & 0xfffu) == 0) {
                    r += 140; g += 150; b += 170;
                }
            }
            if (r > 255) r = 255;
            if (g > 255) g = 255;
            if (b > 255) b = 255;
            row[x] = RGB(r, g, b);
        }
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
}

static void draw_horizon(rect_t space)
{
    rect_t area = rect_intersect(space, gfx_clip_current());
    if (rect_empty(area) || space.w <= 0 || space.h <= 0)
        return;
    const fb_info_t *fb = gfx_info();
    const desktop_palette_t *p = desktop_colors;
    int w = space.w, h = space.h, mid = h * 62 / 100;
    for (int y = area.y; y < area.y + area.h; y++) {
        uint32_t *row = fb->back + (size_t)y * fb->width;
        int r, g, b;
        if (y < mid) {
            int t = (y * 256) / (mid > 0 ? mid : 1);
            r = shade(RGB_R(p->sky_left), 232, t);
            g = shade(RGB_G(p->sky_left), 148, t);
            b = shade(RGB_B(p->sky_left), 116, t);
        } else {
            int t = ((y - mid) * 256) / (h - mid > 0 ? h - mid : 1);
            r = shade(46, 18, t);
            g = shade(42, 22, t);
            b = shade(66, 36, t);
        }
        for (int x = area.x; x < area.x + area.w; x++) {
            int pr = r, pg = g, pb = b;
            /* Soft sun glow centered near horizon */
            int dx = x - w / 2, dy = y - mid;
            int d2 = dx * dx + dy * dy;
            if (d2 < 32000) {
                int glow = (32000 - d2) * 120 / 32000;
                pr += glow; pg += glow * 3 / 4; pb += glow / 3;
            }
            /* Subtle geometric ridge silhouette */
            int ridge = mid - 12 - (sin_lut_fine((x * 4096) / w) * 24 / 1024)
                                 - (sin_lut_fine((x * 9000) / w) * 10 / 1024);
            if (y >= ridge && y < mid + 2) {
                pr = 28; pg = 26; pb = 42;
            }
            if (pr > 255) pr = 255;
            if (pg > 255) pg = 255;
            if (pb > 255) pb = 255;
            row[x] = RGB(pr, pg, pb);
        }
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
}

static void draw_picture_fit(rect_t space, const ciel_wallpaper_t *pic, unsigned fit)
{
    if (fit == 0) {
        gfx_cover_image(space, pic->pixels, pic->width, pic->height);
        return;
    }
    gfx_fill_rect(space.x, space.y, space.w, space.h, RGB(0x14, 0x18, 0x22));
    if (fit == 3) {
        /* Tile */
        rect_t area = rect_intersect(space, gfx_clip_current());
        if (rect_empty(area)) return;
        const fb_info_t *fb = gfx_info();
        for (int y = area.y; y < area.y + area.h; y++) {
            uint32_t *dst = fb->back + (size_t)y * fb->width;
            const uint32_t *src = pic->pixels + ((unsigned)(y - space.y) % pic->height) * pic->width;
            for (int x = area.x; x < area.x + area.w; x++)
                dst[x] = src[(unsigned)(x - space.x) % pic->width];
        }
        gfx_mark_dirty(area.x, area.y, area.w, area.h);
        return;
    }
    int dw = (int)pic->width, dh = (int)pic->height;
    if (fit == 1) {
        /* Fit preserving aspect ratio */
        if ((int64_t)dw * space.h > (int64_t)space.w * dh) {
            dw = space.w;
            dh = (int)((int64_t)pic->height * space.w / pic->width);
        } else {
            dh = space.h;
            dw = (int)((int64_t)pic->width * space.h / pic->height);
        }
    }
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int ox = space.x + (space.w - dw) / 2;
    int oy = space.y + (space.h - dh) / 2;
    rect_t dst_box = rect_make(ox, oy, dw, dh);
    rect_t area = rect_intersect(dst_box, rect_intersect(space, gfx_clip_current()));
    if (rect_empty(area)) return;
    const fb_info_t *fb = gfx_info();
    for (int y = area.y; y < area.y + area.h; y++) {
        unsigned sy = (unsigned)((int64_t)(y - oy) * pic->height / dh);
        if (sy >= pic->height) sy = pic->height - 1;
        uint32_t *dst = fb->back + (size_t)y * fb->width;
        const uint32_t *src = pic->pixels + sy * pic->width;
        for (int x = area.x; x < area.x + area.w; x++) {
            unsigned sx = (unsigned)((int64_t)(x - ox) * pic->width / dw);
            if (sx >= pic->width) sx = pic->width - 1;
            dst[x] = src[sx];
        }
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
}

/* Callers set the clip: the full workspace for a full repaint, or a single
 * exposed rect when repairing the area a moved/closed/minimised window
 * uncovered. */
void shell_draw_wallpaper(void)
{
    rect_t space = wm_workspace();

    if (picture) {
        unsigned fit = (preferences_ux() & CIEL_UX_WP_FIT_MASK) >> CIEL_UX_WP_FIT_SHIFT;
        draw_picture_fit(space, picture, fit);
    } else if (wallpaper_mode == DESKTOP_WALLPAPER_SOLID)
        gfx_fill_rect(0, 0, space.w, space.h, CIEL_WALLPAPER_SOLID_COLOR);
    else if (wallpaper_mode == DESKTOP_WALLPAPER_GRADIENT)
        gfx_gradient_v(0, 0, space.w, space.h, CIEL_WALLPAPER_GRADIENT_TOP,
                       CIEL_WALLPAPER_GRADIENT_BOTTOM);
    else if (wallpaper_mode == DESKTOP_WALLPAPER_AURORA)
        draw_aurora(space);
    else if (wallpaper_mode == DESKTOP_WALLPAPER_HORIZON)
        draw_horizon(space);
    else
        shell_draw_wallpaper_art(space);
    shell_draw_desktop_icons();
}

static void install(desktop_wallpaper_mode_t mode, ciel_wallpaper_t *next)
{
    kfree(picture);
    picture = next;
    color_t top = desktop_colors->sky_left, bottom = desktop_colors->horizon_right;
    if (mode == DESKTOP_WALLPAPER_SOLID)
        top = bottom = CIEL_WALLPAPER_SOLID_COLOR;
    else if (mode == DESKTOP_WALLPAPER_GRADIENT) {
        top = CIEL_WALLPAPER_GRADIENT_TOP;
        bottom = CIEL_WALLPAPER_GRADIENT_BOTTOM;
    }
    wallpaper_mode = mode;
    bus_publish(&(bus_event_t){ BUS_WALLPAPER_CHANGED, mode, top, bottom });
    wm_invalidate_all();
}

static fs_result_t picture_file(char path[FS_PATH_MAX], fs_node_t **node)
{
    path_join(known_path(CIEL_PATH_USER_CONFIG), CIEL_WALLPAPER_FILE, path, FS_PATH_MAX);
    fs_result_t r = fs_walk(fs_root(), path, false, node);
    if (!r && ((*node)->type != FS_FILE || (*node)->vnode.multiple_links))
        return FS_ERR_ACCESS;
    return r;
}

fs_result_t desktop_save_picture(ciel_wallpaper_t *next)
{
    char path[FS_PATH_MAX];
    fs_node_t *node;
    file_t *expected = NULL;
    fs_result_t r = picture_file(path, &node);
    if (!r)
        r = file_open(node, 0, &expected);
    else if (r == FS_ERR_NOENT)
        r = FS_OK;
    if (r)
        return r;
    r = fs_replace(path, expected, next, sizeof(*next) + next->width * next->height * 4);
    file_close(expected);
    if (!r)
        install(DESKTOP_WALLPAPER_PICTURE, next);
    return r;
}

bool desktop_set_wallpaper(desktop_wallpaper_mode_t mode)
{
    if (mode == wallpaper_mode)
        return true;
    ciel_wallpaper_t *next = NULL;
    if (mode == DESKTOP_WALLPAPER_PICTURE) {
        char path[FS_PATH_MAX];
        fs_node_t *node;
        if (picture_file(path, &node) || node->size < sizeof(*next) ||
            node->size > sizeof(*next) + CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT * 4)
            return false;
        next = kmalloc(node->size);
        if (!next || !fs_read_at(node, 0, next, node->size) ||
            !next->width || next->width > CIEL_GUI_IMAGE_WIDTH ||
            !next->height || next->height > CIEL_GUI_IMAGE_HEIGHT ||
            node->size != sizeof(*next) + next->width * next->height * 4) {
            kfree(next);
            return false;
        }
    }
    install(mode, next);
    return true;
}

desktop_wallpaper_mode_t desktop_wallpaper_mode(void)
{
    return wallpaper_mode;
}
