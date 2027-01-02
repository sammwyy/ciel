/* Desktop idle effects draw into the existing back buffer. Keep only the
 * moving tips of the pipes, and let a full repaint restore the desktop. */
#include <arch/platform.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/battery.h>
#include <ciel/device/input.h>
#include <ciel/preferences.h>
#include <ciel/window_manager.h>

enum { AWAKE = -1, LOGO_W = 120, LOGO_H = 54, RADIUS = 8 };
static int mode = AWAKE, preview = AWAKE;
static uint64_t last_input, next_frame;
static unsigned frame, seed;
static const color_t colors[] = {
    0x39cfff, 0xff537e, 0xffbe38, 0x77ef83, 0xc68aff, 0x47ffe1
};

static unsigned roll(unsigned limit)
{
    seed = seed * 1664525 + 1013904223;
    return (seed >> 8) % limit;
}

static color_t shade(color_t c, unsigned intensity)
{
    unsigned white = intensity > 255 ? intensity - 255 : 0;
    intensity = MIN(intensity, 255u);
    return RGB(MIN(255u, RGB_R(c) * intensity / 255 + white),
               MIN(255u, RGB_G(c) * intensity / 255 + white),
               MIN(255u, RGB_B(c) * intensity / 255 + white));
}

static void clear_screen(void)
{
    const fb_info_t *fb = gfx_info();
    if (fb && fb->band_h > 0) {
        for (int by = 0; by < fb->height; by += fb->band_h) {
            int bh = MIN(fb->band_h, fb->height - by);
            rect_t band = rect_make(0, by, fb->width, bh);
            gfx_band_begin(by, band);
            gfx_clear(0);
            gfx_present_band(band);
        }
        gfx_band_end();
    } else {
        gfx_clip_reset();
        gfx_clear(0);
    }
}

static void bounce(void)
{
    static int x, y, dx, dy;
    static unsigned color;
    const fb_info_t *fb = gfx_info();
    if (!frame) {
        x = gfx_width()/3;
        y = gfx_height()/3;
        dx = 4;
        dy = 3;
        color = 0;
    }
    int ox = x, oy = y;
    bool side = x + dx < 0 || x + dx + LOGO_W > gfx_width();
    bool end = y + dy < 0 || y + dy + LOGO_H > gfx_height();
    if (side || end)
        color = (color + 1) % ARRAY_SIZE(colors);
    if (side)
        dx = -dx;
    if (end)
        dy = -dy;
    x += dx;
    y += dy;
    if (fb->band_h > 0) {
        int x0 = MIN(ox, x), y0 = MIN(oy, y);
        int x1 = MAX(ox + LOGO_W, x + LOGO_W), y1 = MAX(oy + LOGO_H, y + LOGO_H);
        for (int by = y0; by < y1; by += fb->band_h) {
            int bh = MIN(fb->band_h, y1 - by);
            rect_t band = rect_make(x0, by, x1 - x0, bh);
            gfx_band_begin(by, band);
            gfx_fill_rect(band.x, band.y, band.w, band.h, 0);
            shell_draw_logo(x, y);
            rect_t lr = rect_intersect(rect_make(x, y, LOGO_W, LOGO_H), band);
            for (int i = lr.y; i < lr.y + lr.h; i++)
                for (int j = lr.x; j < lr.x + lr.w; j++)
                    fb_write_px(fb, j, i, shade(colors[color], RGB_B(fb_read_px(fb, j, i))));
            gfx_present_band(band);
        }
        gfx_band_end();
        return;
    }
    gfx_fill_rect(ox, oy, LOGO_W, LOGO_H, 0);
    shell_draw_logo(x, y);
    for (int i = y; i < y + LOGO_H; i++)
        for (int j = x; j < x + LOGO_W; j++)
            fb_write_px(fb, j, i, shade(colors[color], RGB_B(fb_read_px(fb, j, i))));
}

/* Three projected axes. The cylinder's highlight runs along the axis;
 * a round coupling hides the seam whenever the direction changes. */
typedef struct { int x, y, dx, dy, steps; color_t color; } pipe_t;
static pipe_t pipes[3];

static void stamp(pipe_t *p, bool joint)
{
    const fb_info_t *fb = gfx_info();
    int r = RADIUS + (joint ? 3 : 0);
    rect_t box = rect_intersect(rect_make(p->x - r, p->y - r, 2 * r + 1, 2 * r + 1),
                                rect_make(0, 0, fb->width, fb->height));
    if (rect_empty(box))
        return;
    if (fb->band_h > 0) {
        gfx_band_begin(box.y, box);
        gfx_fill_rect(box.x, box.y, box.w, box.h, 0);
    }
    for (int y = -r; y <= r; y++) {
        int sy = p->y + y;
        if (sy < box.y || sy >= box.y + box.h)
            continue;
        for (int x = -r; x <= r; x++) {
            if (x*x + y*y > r*r)
                continue;
            int sx = p->x + x;
            if (sx < box.x || sx >= box.x + box.w)
                continue;
            int d = p->dx ? (p->dx*y - p->dy*x) * (p->dx > 0 ? 1 : -1) / 4 : x;
            int light = joint ? (x+3)*(x+3) + (y+4)*(y+4) : (d+3)*(d+3)*2;
            int value = MAX(38, 238 - light*2) + MAX(0, 168 - light*19);
            fb_write_px(fb, sx, sy, shade(p->color, value));
        }
    }
    if (fb->band_h > 0) {
        gfx_present_band(box);
        gfx_band_end();
    } else {
        gfx_mark_dirty(box.x, box.y, box.w, box.h);
    }
}

static void turn(pipe_t *p)
{
    static const int axes[][2] = {{4,2}, {4,-2}, {0,4}};
    unsigned axis = roll(3);
    if (p->dx || p->dy) {
        unsigned old = !p->dx ? 2 : p->dx*p->dy < 0;
        axis = (old + 1 + roll(2)) % 3;
    }
    int sign = roll(2) ? 1 : -1;
    p->dx = axes[axis][0] * sign;
    p->dy = axes[axis][1] * sign;
    p->steps = 14 + roll(32);
    stamp(p, true);
}

static void grow(void)
{
    int w = gfx_width(), h = gfx_height();
    if (!(frame % 560)) {
        clear_screen();
        for (unsigned i = 0; i < ARRAY_SIZE(pipes); i++) {
            pipes[i] = (pipe_t){.x = w*(i+1)/4, .y = h/4 + (int)roll(h/2),
                                .color = colors[(i + frame/560*3) % ARRAY_SIZE(colors)]};
            turn(&pipes[i]);
        }
    }
    for (unsigned i = 0; i < ARRAY_SIZE(pipes); i++) {
        pipe_t *p = pipes+i;
        if (!p->steps)
            turn(p);
        int x = p->x + p->dx, y = p->y + p->dy;
        if (x < 12 || x >= w-12 || y < 12 || y >= h-12) {
            p->steps = 0;
            continue;
        }
        p->x = x;
        p->y = y;
        stamp(p, false);
        p->steps--;
    }
}

void desktop_idle_reset(void)
{
    mode = preview = AWAKE;
    last_input = timer_ticks();
}

void desktop_idle_preview(unsigned effect)
{
    preview = effect;
}

bool desktop_idle_input(void)
{
    last_input = timer_ticks();
    if (mode == AWAKE)
        return false;
    if (mode == CIEL_SCREEN_OFF)
        gfx_display_sleep(false);
    mode = AWAKE;
    wm_invalidate_all();
    klog("[idle] awake\n");
    return true;
}

uint64_t desktop_idle_deadline(void)
{
    return mode == AWAKE ? 0 : next_frame;
}

static bool due(uint64_t now, unsigned delay, bool sleep)
{
    unsigned minutes = ciel_idle_minutes(preferences_power(), delay, sleep);
    return minutes != CIEL_IDLE_NEVER && now - last_input >= minutes * 60000u;
}

bool desktop_idle_frame(uint64_t now)
{
    /* Never hide a shutdown warning or interrupt a drag. Defer button
     * previews until release so the triggering click cannot wake them. */
    if (battery_shutdown_at()) {
        preview = AWAKE;
        desktop_idle_input();
        return false;
    }
    if (mode == AWAKE && (mouse_buttons() || wm_pointer_captured())) {
        last_input = now;
        return false;
    }
    const ciel_idle_t *idle = preferences_idle();
    int wanted = mode;
    if (preview != AWAKE) {
        wanted = preview;
        last_input = now;
        preview = AWAKE;
    } else if (due(now, idle->sleep, true))
        wanted = CIEL_SCREEN_OFF;
    else if (mode == AWAKE && due(now, idle->start, false))
        wanted = idle->saver;
    if (wanted == AWAKE)
        return false;
    if (mode != wanted) {
        mode = wanted;
        frame = 0;
        seed = now;
        next_frame = now;
        gfx_hide_cursor();
        clear_screen();
        klog("[idle] %s\n", mode == CIEL_SCREEN_OFF ? "display off" :
             mode == CIEL_SAVER_LOGO ? "Ciel" : "pipes");
        if (mode == CIEL_SCREEN_OFF) {
            if (gfx_info()->band_h <= 0)
                gfx_present();
            gfx_display_sleep(true);
            next_frame = ~(uint64_t)0;
        }
    }
    if (now >= next_frame) {
        if (mode == CIEL_SAVER_LOGO)
            bounce();
        else
            grow();
        if (gfx_info()->band_h <= 0)
            gfx_present();
        frame++;
        next_frame = now + (preferences_power() == CIEL_POWER_SAVER ? 66 : 40);
    }
    return true;
}
