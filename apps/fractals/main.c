#include <GL/gl.h>
#include <ciel/api.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    double cx, cy, scale;
    double jx, jy;
    int mode;    /* 0 = Mandelbrot, 1 = Julia, 2 = Burning Ship, 3 = Multibrot z^3 */
    int palette; /* 0 = Electric, 1 = Fire, 2 = Prism, 3 = Gold */
    int max_iter;
    GLfloat color_shift;
} fractal_uni_t;

static inline GLfloat fast_log2f(GLfloat x)
{
    union { GLfloat f; uint32_t i; } u = { x };
    GLfloat y = (GLfloat)u.i * 1.1920928955078125e-7f - 126.94269504f;
    return y;
}

static inline int fast_floor_i(GLfloat x)
{
    int i = (int)x;
    return (x < (GLfloat)i) ? (i - 1) : i;
}

static uint32_t palette_color(GLfloat t, int pal)
{
    GLfloat r, g, b;
    if (pal == 0) {
        /* Electric Cyan / Sapphire / Gold */
        r = 0.5f + 0.5f * gl_fast_cos(6.28318f * (t + 0.00f));
        g = 0.5f + 0.5f * gl_fast_cos(6.28318f * (t + 0.14f));
        b = 0.5f + 0.5f * gl_fast_cos(6.28318f * (t + 0.34f));
    } else if (pal == 1) {
        /* Molten Fire */
        GLfloat s = t - (GLfloat)fast_floor_i(t);
        r = s < 0.35f ? (s / 0.35f) : 1.0f;
        g = s < 0.25f ? 0.0f : (s < 0.72f ? (s - 0.25f) / 0.47f : 1.0f);
        b = s < 0.65f ? 0.05f : (s - 0.65f) / 0.35f;
    } else if (pal == 2) {
        /* Neon Prism */
        r = 0.5f + 0.5f * gl_fast_sin(6.28318f * t);
        g = 0.5f + 0.5f * gl_fast_sin(6.28318f * t + 2.094f);
        b = 0.5f + 0.5f * gl_fast_sin(6.28318f * t + 4.188f);
    } else {
        /* Classic Deep Indigo & Gold */
        GLfloat s = 0.5f - 0.5f * gl_fast_cos(6.28318f * t);
        r = 0.06f + 0.94f * s * s;
        g = 0.08f + 0.76f * s;
        b = 0.22f + 0.65f * (1.0f - s) * s * 2.5f;
    }
    return gl_pack_rgba(r, g, b, 1.0f);
}

static uint32_t fractal_shader(int x, int y, int w, int h, const void *ud)
{
    const fractal_uni_t *u = (const fractal_uni_t *)ud;
    double aspect = (double)w / (double)(h > 0 ? h : 1);
    double px = u->cx + (((double)x / (double)w) - 0.5) * u->scale * aspect;
    double py = u->cy + (((double)y / (double)h) - 0.5) * u->scale;

    double zx, zy, cx, cy;
    if (u->mode == 1) {
        zx = px; zy = py;
        cx = u->jx; cy = u->jy;
    } else {
        zx = 0.0; zy = 0.0;
        cx = px; cy = py;
    }

    int iter = 0;
    int max_i = u->max_iter;
    double r2 = 0.0;
    if (u->mode == 0 || u->mode == 1) {
        /* Quick cardioid/bulb interior skip for Mandelbrot */
        if (u->mode == 0) {
            double q = (cx - 0.25) * (cx - 0.25) + cy * cy;
            if (q * (q + (cx - 0.25)) <= 0.25 * cy * cy ||
                (cx + 1.0) * (cx + 1.0) + cy * cy <= 0.0625)
                return 0xFF060914u;
        }
        while (iter < max_i) {
            double x2 = zx * zx, y2 = zy * zy;
            r2 = x2 + y2;
            if (r2 > 16.0)
                break;
            zy = 2.0 * zx * zy + cy;
            zx = x2 - y2 + cx;
            iter++;
        }
    } else if (u->mode == 2) {
        /* Burning Ship */
        while (iter < max_i) {
            double x2 = zx * zx, y2 = zy * zy;
            r2 = x2 + y2;
            if (r2 > 16.0)
                break;
            double ax = zx < 0.0 ? -zx : zx;
            double ay = zy < 0.0 ? -zy : zy;
            zy = 2.0 * ax * ay + cy;
            zx = x2 - y2 + cx;
            iter++;
        }
    } else {
        /* Multibrot z^3 + c */
        while (iter < max_i) {
            double x2 = zx * zx, y2 = zy * zy;
            r2 = x2 + y2;
            if (r2 > 16.0)
                break;
            double nx = zx * (x2 - 3.0 * y2) + cx;
            double ny = zy * (3.0 * x2 - y2) + cy;
            zx = nx; zy = ny;
            iter++;
        }
    }

    if (iter >= max_i)
        return 0xFF060914u;

    /* Smooth escape-time coloring */
    GLfloat smooth = (GLfloat)iter - fast_log2f(fast_log2f((GLfloat)r2) * 0.5f);
    GLfloat t = smooth * 0.032f + u->color_shift;
    return palette_color(t, u->palette);
}

static void reset_view(fractal_uni_t *u)
{
    if (u->mode == 0) {
        u->cx = -0.55; u->cy = 0.0; u->scale = 2.55;
    } else if (u->mode == 1) {
        u->cx = 0.0; u->cy = 0.0; u->scale = 2.75;
    } else if (u->mode == 2) {
        u->cx = -0.45; u->cy = -0.42; u->scale = 2.95;
    } else {
        u->cx = 0.0; u->cy = 0.0; u->scale = 2.85;
    }
    u->max_iter = 64;
}

int main(void)
{
    unsigned w = 480, h = 360;
    if (glIsLowMemory()) {
        w = 340;
        h = 260;
    }
    int win = ciel_gui_open("Fractals", w, h);
    if (win < 0)
        return 1;
    ciel_gui_size_t sz = {w, h};
    ciel_gui_surface_size(win, &sz);
    if (sz.width && sz.height) {
        w = sz.width;
        h = sz.height;
    }
    gl_context_t *ctx = glCreateContext(w, h, 0);
    if (!ctx) {
        ciel_gui_close(win);
        return 1;
    }
    ciel_gui_timer(win, 40);

    fractal_uni_t u = { .mode = 0, .palette = 0, .jx = -0.745, .jy = 0.186 };
    reset_view(&u);

    bool animate = false;
    GLfloat anim_t = 0.0f;
    unsigned refine_step = 2; /* 2 = coarse preview, 1 = full 1:1 sharp, 0 = settled */
    bool dirty = true;
    uint32_t last_tick = glGetTicksMs();

    bool running = true;
    while (running) {
        ciel_gui_event_t ev;
        if (ciel_gui_event(win, &ev) <= 0)
            break;
        if (ev.type == CIEL_GUI_CLOSE) {
            running = false;
        } else if (ev.type == CIEL_GUI_RESIZE) {
            ciel_gui_size_t nsz = {0, 0};
            if (!ciel_gui_surface_size(win, &nsz) && nsz.width >= 140 && nsz.height >= 100) {
                w = nsz.width;
                h = nsz.height;
                glResizeContext(ctx, w, h);
                refine_step = 2;
                dirty = true;
            }
        } else if (ev.type == CIEL_GUI_MOUSE) {
            double aspect = (double)w / (double)(h > 0 ? h : 1);
            if ((int32_t)ev.ch != 0) {
                double factor = ((int32_t)ev.ch > 0) ? 0.65 : 1.5;
                u.scale *= factor;
                if (u.scale < 1e-11) u.scale = 1e-11;
                if (u.scale > 6.0) u.scale = 6.0;
                u.max_iter = u.scale < 0.02 ? 128 : (u.scale < 0.25 ? 96 : 64);
                refine_step = 2;
                dirty = true;
            } else if (ev.code & (CIEL_GUI_MOUSE_LEFT | CIEL_GUI_MOUSE_RIGHT)) {
                u.cx += (((double)ev.x / (double)w) - 0.5) * u.scale * aspect;
                u.cy += (((double)ev.y / (double)h) - 0.5) * u.scale;
                u.scale *= (ev.code & CIEL_GUI_MOUSE_LEFT) ? 0.55 : 1.8;
                if (u.scale < 1e-11) u.scale = 1e-11;
                if (u.scale > 6.0) u.scale = 6.0;
                u.max_iter = u.scale < 0.02 ? 128 : (u.scale < 0.25 ? 96 : 64);
                refine_step = 2;
                dirty = true;
            }
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.code == CIEL_KEY_ESCAPE || ev.ch == 'q' || ev.ch == 'Q')
                running = false;
            else if (ev.ch >= '1' && ev.ch <= '4') {
                u.mode = ev.ch - '1';
                animate = (u.mode == 1);
                reset_view(&u);
                refine_step = 2;
                dirty = true;
            } else if (ev.ch == 'p' || ev.ch == 'P') {
                u.palette = (u.palette + 1) % 4;
                refine_step = 1;
                dirty = true;
            } else if (ev.ch == 'r' || ev.ch == 'R') {
                reset_view(&u);
                refine_step = 2;
                dirty = true;
            } else if (ev.ch == ' ') {
                animate = !animate;
                dirty = true;
            } else if (ev.code == CIEL_KEY_LEFT)  { u.cx -= u.scale * 0.14; refine_step = 2; dirty = true; }
            else if (ev.code == CIEL_KEY_RIGHT) { u.cx += u.scale * 0.14; refine_step = 2; dirty = true; }
            else if (ev.code == CIEL_KEY_UP)    { u.cy -= u.scale * 0.14; refine_step = 2; dirty = true; }
            else if (ev.code == CIEL_KEY_DOWN)  { u.cy += u.scale * 0.14; refine_step = 2; dirty = true; }
        } else if (ev.type == CIEL_GUI_TIMER) {
            uint32_t now = glGetTicksMs();
            GLfloat dt = (GLfloat)(now - last_tick) * 0.001f;
            if (dt > 0.1f) dt = 0.1f;
            last_tick = now;
            if (animate) {
                anim_t += dt;
                u.color_shift += dt * 0.15f;
                if (u.mode == 1) {
                    u.jx = -0.76 + 0.18 * (double)gl_fast_cos(anim_t * 0.7f);
                    u.jy =  0.12 + 0.16 * (double)gl_fast_sin(anim_t * 0.9f);
                }
                refine_step = 2;
                dirty = true;
            }
            if (dirty || refine_step > 0) {
                unsigned step = refine_step ? refine_step : 1;
                glRunFullscreenShader(fractal_shader, &u, step);

                static const char *const names[4] = {"Mandelbrot", "Julia", "Burning Ship", "Multibrot z3"};
                static const char *const pals[4] = {"Electric", "Fire", "Prism", "Gold"};
                char hud[96];
                double zoom = 2.6 / u.scale;
                snprintf(hud, sizeof(hud), "%s | %s | %.1fx | iter:%d",
                         names[u.mode], pals[u.palette], zoom, u.max_iter);
                glDrawText(8, 8, hud, 0xFFF2F7FFu, 0xAA060A16u);
                glDrawText(8, (int)h - 15, "Click:Zoom  [1-4]Type [P]Palette [Space]Anim [R]Reset",
                           0xFFC8D8F4u, 0x96060A16u);
                glSwapBuffers(win);
                dirty = false;
                if (!animate)
                    refine_step = (step > 1) ? 1 : 0;
            }
        }
    }

    glDestroyContext(ctx);
    ciel_gui_close(win);
    return 0;
}
