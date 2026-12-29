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

static void bounce(void)
{
    static int x, y, dx, dy;
    static unsigned color;
    if (!frame) {
        x = gfx_width()/3;
        y = gfx_height()/3;
        dx = 4;
        dy = 3;
        color = 0;
    }
    gfx_fill_rect(x, y, LOGO_W, LOGO_H, 0);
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
    shell_draw_logo(x, y);
    const fb_info_t *fb = gfx_info();
    for (int i = y; i < y + LOGO_H; i++) {
        uint32_t *row = fb->back + i * fb->width + x;
        for (int j = 0; j < LOGO_W; j++)
            row[j] = shade(colors[color], RGB_B(row[j]));
    }
}

/* Three projected axes. The cylinder's highlight runs along the axis;
 * a round coupling hides the seam whenever the direction changes. */
typedef struct { int x, y, dx, dy, steps; color_t color; } pipe_t;
static pipe_t pipes[3];

static void stamp(pipe_t *p, bool joint)
{
    const fb_info_t *fb = gfx_info();
    int r = RADIUS + (joint ? 3 : 0);
    for (int y = -r; y <= r; y++) {
        uint32_t *row = fb->back + (p->y+y)*fb->width + p->x;
        for (int x = -r; x <= r; x++) {
            if (x*x + y*y > r*r)
                continue;
            int d = p->dx ? (p->dx*y - p->dy*x) * (p->dx > 0 ? 1 : -1) / 4 : x;
            int light = joint ? (x+3)*(x+3) + (y+4)*(y+4) : (d+3)*(d+3)*2;
            int value = MAX(38, 238 - light*2) + MAX(0, 168 - light*19);
            row[x] = shade(p->color, value);
        }
    }
    gfx_mark_dirty(p->x-r, p->y-r, 2*r+1, 2*r+1);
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
        gfx_clear(0);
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
        gfx_clip_reset();
        gfx_clear(0);
        klog("[idle] %s\n", mode == CIEL_SCREEN_OFF ? "display off" :
             mode == CIEL_SAVER_LOGO ? "Ciel" : "pipes");
        if (mode == CIEL_SCREEN_OFF) {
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
        gfx_present();
        frame++;
        next_frame = now + (preferences_power() == CIEL_POWER_SAVER ? 66 : 40);
    }
    return true;
}
