#include <GL/gl.h>
#include <ciel/api.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static int8_t   sin_i8[256];
static uint32_t plasma_pal[256];
static uint8_t *tun_dist;
static uint8_t *tun_ang;
static uint8_t *tun_fog;
static unsigned tun_w, tun_h;

static inline int fast_floor_i(GLfloat x)
{
    int i = (int)x;
    return x < (GLfloat)i ? i - 1 : i;
}

static inline GLfloat clamp01(GLfloat v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static void init_luts(void)
{
    for (int i = 0; i < 256; i++) {
        GLfloat a = (GLfloat)i * (6.2831853f / 256.0f);
        sin_i8[i] = (int8_t)(gl_fast_sin(a) * 126.0f);
        GLfloat r = 0.5f + 0.5f * gl_fast_sin(a);
        GLfloat g = 0.5f + 0.5f * gl_fast_sin(a + 2.094395f);
        GLfloat b = 0.5f + 0.5f * gl_fast_sin(a + 4.188790f);
        plasma_pal[i] = gl_pack_rgba(r, g, b, 1.0f);
    }
}

static void rebuild_tunnel_lut(unsigned rw, unsigned rh)
{
    if (tun_w == rw && tun_h == rh && tun_dist)
        return;
    free(tun_dist); free(tun_ang); free(tun_fog);
    size_t n = (size_t)rw * rh;
    tun_dist = malloc(n);
    tun_ang  = malloc(n);
    tun_fog  = malloc(n);
    if (!tun_dist || !tun_ang || !tun_fog) {
        free(tun_dist); free(tun_ang); free(tun_fog);
        tun_dist = tun_ang = tun_fog = NULL;
        tun_w = tun_h = 0;
        return;
    }
    tun_w = rw;
    tun_h = rh;
    GLfloat inv_h = 2.0f / (GLfloat)rh;
    GLfloat cx = (GLfloat)rw * 0.5f;
    GLfloat cy = (GLfloat)rh * 0.5f;
    for (unsigned y = 0; y < rh; y++) {
        GLfloat dy = ((GLfloat)y - cy) * inv_h;
        for (unsigned x = 0; x < rw; x++) {
            GLfloat dx = ((GLfloat)x - cx) * inv_h;
            GLfloat d = gl_fast_sqrt(dx * dx + dy * dy + 0.002f);
            unsigned idx = y * rw + x;
            int z = (int)(48.0f / d);
            int a = (int)((gl_fast_atan2(dy, dx) + 3.1415926f) * (256.0f / 6.2831853f));
            int f = (int)(clamp01(d * 1.45f) * 255.0f);
            tun_dist[idx] = (uint8_t)(z & 255);
            tun_ang[idx]  = (uint8_t)(a & 255);
            tun_fog[idx]  = (uint8_t)f;
        }
    }
}

/* 1. Pure-integer LUT Demoscene Plasma Waves (~20x faster!) */
static void render_plasma(uint32_t *fb, unsigned w, unsigned h, GLfloat time)
{
    int t1 = (int)(time * 58.0f);
    int t2 = (int)(time * 43.0f);
    int t3 = (int)(time * 31.0f);
    int cx = (int)w / 2 + (sin_i8[(t3) & 255] * (int)w) / 360;
    int cy = (int)h / 2 + (sin_i8[(t2 + 64) & 255] * (int)h) / 360;
    for (unsigned y = 0; y < h; y++) {
        int fy = (int)(y * 220u / h);
        int vy = sin_i8[(fy + t2) & 255];
        int dy = (int)y - cy;
        int dy2 = dy * dy;
        uint32_t *row = fb + y * w;
        for (unsigned x = 0; x < w; x++) {
            int fx = (int)(x * 240u / w);
            int dx = (int)x - cx;
            int d2 = (dx * dx + dy2) >> 5;
            int v = sin_i8[(fx + t1) & 255] +
                    vy +
                    sin_i8[(((fx + fy) >> 1) + t3) & 255] +
                    sin_i8[(d2 - t1) & 255];
            row[x] = plasma_pal[((v >> 2) + 128 + t3) & 255];
        }
    }
}

/* 2. Precomputed-LUT 3D Perspective Neon Warp Tunnel (~30x faster!) */
static void render_tunnel(uint32_t *fb, unsigned w, unsigned h, GLfloat time)
{
    if (!tun_dist || tun_w != w || tun_h != h)
        return;
    int tz = (int)(time * 95.0f);
    int ta = (int)(time * 28.0f);
    size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) {
        uint8_t z = (uint8_t)(tun_dist[i] + tz);
        uint8_t a = (uint8_t)(tun_ang[i] + ta);
        unsigned fog = tun_fog[i];
        bool cell = (((z >> 4) + (a >> 4)) & 1) != 0;
        unsigned ring = (unsigned)(sin_i8[(z * 2) & 255] + 128); /* 0..255 */
        unsigned r = cell ? (36u + ((ring * 184u) >> 8)) : 16u;
        unsigned g = cell ? (216u - ((ring * 96u) >> 8)) : (46u + ((ring * 88u) >> 8));
        unsigned b = cell ? 250u : (108u + ((ring * 114u) >> 8));
        r = (r * fog) >> 8;
        g = (g * fog) >> 8;
        b = (b * fog) >> 8;
        if (fog < 72u) {
            unsigned glow = (72u - fog) * 3u;
            r = (r + glow > 255u) ? 255u : (r + glow);
            g = (g + glow > 255u) ? 255u : (g + glow);
            b = (b + glow > 255u) ? 255u : (b + glow);
        }
        fb[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

/* 3. Real-time Raytraced Chrome Spheres (hoisted constants + direct pixel loop) */
static void render_spheres(uint32_t *fb, unsigned w, unsigned h, GLfloat time, unsigned step)
{
    GLfloat bx[3] = {
        gl_fast_sin(time * 1.15f) * 1.25f,
        gl_fast_cos(time * 0.85f) * 1.10f,
        gl_fast_sin(time * 0.65f + 2.1f) * 0.70f
    };
    GLfloat by[3] = {
        0.15f + gl_fast_cos(time * 1.45f) * 0.35f,
        0.05f + gl_fast_sin(time * 1.25f) * 0.38f,
        0.48f + gl_fast_cos(time * 1.05f) * 0.25f
    };
    GLfloat bz[3] = {
        gl_fast_cos(time * 1.15f) * 0.90f,
        gl_fast_sin(time * 0.85f) * 1.00f - 0.35f,
        gl_fast_cos(time * 0.65f + 2.1f) * 0.75f - 0.45f
    };
    static const GLfloat tint[3][3] = {
        {0.95f, 0.35f, 0.42f},
        {0.32f, 0.92f, 0.65f},
        {0.36f, 0.65f, 1.00f},
    };
    const gl_vec3_t ro = {0.0f, 0.35f, 3.3f};
    const gl_vec3_t ldir = gl_vec3_norm(gl_vec3(0.55f, 0.82f, 0.45f));
    /* Precompute sphere origin vectors & c terms once per frame! */
    GLfloat ocx[3], ocy[3], ocz[3], occ[3];
    for (int i = 0; i < 3; i++) {
        ocx[i] = ro.x - bx[i];
        ocy[i] = ro.y - by[i];
        ocz[i] = ro.z - bz[i];
        occ[i] = ocx[i]*ocx[i] + ocy[i]*ocy[i] + ocz[i]*ocz[i] - 0.58f*0.58f;
    }
    GLfloat aspect = (GLfloat)w / (GLfloat)h;
    GLfloat inv_w = 2.0f / (GLfloat)w;
    GLfloat inv_h = 2.0f / (GLfloat)h;

    for (unsigned y = 0; y < h; y += step) {
        GLfloat ny = (1.0f - ((GLfloat)y + 0.5f) * inv_h) * 0.65f - 0.08f;
        for (unsigned x = 0; x < w; x += step) {
            GLfloat nx = (((GLfloat)x + 0.5f) * inv_w - 1.0f) * aspect * 0.65f;
            GLfloat inv_d = gl_fast_inv_sqrt(nx * nx + ny * ny + 1.0f);
            GLfloat rdx = nx * inv_d, rdy = ny * inv_d, rdz = -inv_d;

            GLfloat best_t = 1e9f;
            int hit = -1;
            for (int i = 0; i < 3; i++) {
                GLfloat b = ocx[i]*rdx + ocy[i]*rdy + ocz[i]*rdz;
                GLfloat disc = b * b - occ[i];
                if (disc > 0.0f) {
                    GLfloat t = -b - gl_fast_sqrt(disc);
                    if (t > 0.05f && t < best_t) { best_t = t; hit = i; }
                }
            }
            uint32_t col;
            if (hit >= 0) {
                GLfloat px = ro.x + rdx * best_t;
                GLfloat py = ro.y + rdy * best_t;
                GLfloat pz = ro.z + rdz * best_t;
                GLfloat nxn = (px - bx[hit]) * (1.0f / 0.58f);
                GLfloat nyn = (py - by[hit]) * (1.0f / 0.58f);
                GLfloat nzn = (pz - bz[hit]) * (1.0f / 0.58f);
                GLfloat ddn = 2.0f * (rdx * nxn + rdy * nyn + rdz * nzn);
                GLfloat rfx = rdx - ddn * nxn;
                GLfloat rfy = rdy - ddn * nyn;
                GLfloat rfz = rdz - ddn * nzn;
                GLfloat er, eg, eb;
                if (rfy < -0.02f) {
                    GLfloat ft = (-0.95f - py) / rfy;
                    bool ck = ((fast_floor_i((px + rfx * ft) * 1.4f) +
                                fast_floor_i((pz + rfz * ft) * 1.4f)) & 1) != 0;
                    er = ck ? 0.15f : 0.78f; eg = ck ? 0.22f : 0.84f; eb = ck ? 0.35f : 0.92f;
                } else {
                    GLfloat sy = clamp01(rfy * 1.6f);
                    er = 0.70f * (1.0f - sy) + 0.10f * sy;
                    eg = 0.84f * (1.0f - sy) + 0.28f * sy;
                    eb = 0.98f * (1.0f - sy) + 0.78f * sy;
                }
                GLfloat diff = nxn * ldir.x + nyn * ldir.y + nzn * ldir.z;
                if (diff < 0.0f) diff = 0.0f;
                GLfloat sp = rfx * ldir.x + rfy * ldir.y + rfz * ldir.z;
                GLfloat spec = 0.0f;
                if (sp > 0.0f) { GLfloat s2 = sp * sp; GLfloat s4 = s2 * s2; spec = s4 * s4 * 1.15f; }
                GLfloat k = 0.20f + 0.45f * diff;
                col = gl_pack_rgba(tint[hit][0] * k + er * 0.48f + spec,
                                   tint[hit][1] * k + eg * 0.48f + spec,
                                   tint[hit][2] * k + eb * 0.48f + spec, 1.0f);
            } else if (rdy < -0.01f) {
                GLfloat t = (-0.95f - ro.y) / rdy;
                if (t > 0.0f && t < 35.0f) {
                    GLfloat fx = ro.x + rdx * t;
                    GLfloat fz = ro.z + rdz * t;
                    bool ck = ((fast_floor_i(fx * 1.4f) + fast_floor_i(fz * 1.4f)) & 1) != 0;
                    GLfloat sh = 1.0f;
                    for (int i = 0; i < 3; i++) {
                        GLfloat dx = fx - bx[i], dz = fz - bz[i];
                        GLfloat d2 = dx * dx + dz * dz;
                        if (d2 < 0.44f) sh *= 0.35f + d2 * 1.45f;
                    }
                    GLfloat fog = clamp01(1.0f - t * 0.045f);
                    GLfloat b0 = (ck ? 0.16f : 0.78f) * sh * fog + 0.56f * (1.0f - fog);
                    GLfloat b1 = (ck ? 0.24f : 0.84f) * sh * fog + 0.72f * (1.0f - fog);
                    GLfloat b2 = (ck ? 0.36f : 0.92f) * sh * fog + 0.90f * (1.0f - fog);
                    col = gl_pack_rgba(b0, b1, b2, 1.0f);
                } else {
                    col = 0xFF8FB8E6u;
                }
            } else {
                GLfloat sy = clamp01(rdy * 2.2f);
                col = gl_pack_rgba(0.68f * (1.0f - sy) + 0.08f * sy,
                                   0.84f * (1.0f - sy) + 0.24f * sy,
                                   0.98f * (1.0f - sy) + 0.72f * sy, 1.0f);
            }
            for (unsigned dy = 0; dy < step && y + dy < h; dy++) {
                uint32_t *dst = fb + (y + dy) * w + x;
                for (unsigned dx = 0; dx < step && x + dx < w; dx++)
                    dst[dx] = col;
            }
        }
    }
}

/* 4. Hyperdrive Starfield & Nebula Swirl (fast LUT + hoisted constants) */
static void render_warp(uint32_t *fb, unsigned w, unsigned h, GLfloat time)
{
    if (!tun_dist || tun_w != w || tun_h != h)
        return;
    int t1 = (int)(time * 72.0f);
    int t2 = (int)(time * 40.0f);
    size_t n = (size_t)w * h;
    for (size_t i = 0; i < n; i++) {
        uint8_t z = tun_dist[i];
        uint8_t a = tun_ang[i];
        unsigned fog = tun_fog[i];
        int wave = sin_i8[((a * 3) + (z >> 1) - t2) & 255] +
                   sin_i8[((z * 2) - t1) & 255]; /* -252..252 */
        unsigned neb = (unsigned)(wave + 256) >> 1; /* 0..255 */
        unsigned ray = (unsigned)(sin_i8[((a * 8) + t2) & 255] + 128);
        unsigned streak = (ray > 238u && fog > 24u) ? ((ray - 238u) * 14u) : 0u;
        unsigned r = ((12u + ((neb * 155u) >> 8)) * fog) >> 8;
        unsigned g = ((22u + ((neb * 72u)  >> 8)) * fog) >> 8;
        unsigned b = ((48u + ((neb * 200u) >> 8)) * fog) >> 8;
        if (streak) {
            r = (r + streak > 255u) ? 255u : (r + streak);
            g = (g + streak > 255u) ? 255u : (g + streak);
            b = (b + streak > 255u) ? 255u : (b + streak);
        }
        fb[i] = 0xFF000000u | (r << 16) | (g << 8) | b;
    }
}

int main(void)
{
    bool low_mem = glIsLowMemory();
    unsigned w = low_mem ? 320 : 440, h = low_mem ? 240 : 330;
    int win = ciel_gui_open("Shader Toy", w, h);
    if (win < 0)
        return 1;
    ciel_gui_size_t sz = {w, h};
    ciel_gui_surface_size(win, &sz);
    if (sz.width && sz.height) {
        w = sz.width;
        h = sz.height;
    }

    /* Bounded internal render size -> O(1) RAM & silky FPS at ANY window size! */
    unsigned max_rw = low_mem ? 180u : 240u;
    unsigned max_rh = low_mem ? 135u : 180u;
    unsigned rw = w, rh = h;
    glFitResolution(w, h, max_rw, max_rh, &rw, &rh);
    gl_context_t *ctx = glCreateContext(rw, rh, 0);
    if (!ctx) {
        ciel_gui_close(win);
        return 1;
    }

    init_luts();
    rebuild_tunnel_lut(rw, rh);
    ciel_gui_timer(win, 16);

    int mode = 0;
    bool paused = false;
    bool fast_mode = true;
    GLfloat sim_t = 0.0f;
    uint32_t last_tick = glGetTicksMs();
    uint32_t fps_tick = last_tick;
    unsigned frames = 0, fps = 0;

    static const char *const names[4] = {
        "Plasma", "Neon Tunnel", "Chrome Spheres", "Hyperdrive"
    };

    bool running = true;
    while (running) {
        ciel_gui_event_t ev;
        if (ciel_gui_event(win, &ev) <= 0)
            break;
        if (ev.type == CIEL_GUI_CLOSE) {
            running = false;
        } else if (ev.type == CIEL_GUI_RESIZE) {
            ciel_gui_size_t nsz = {0, 0};
            if (!ciel_gui_surface_size(win, &nsz) && nsz.width >= 96 && nsz.height >= 72) {
                w = nsz.width;
                h = nsz.height;
                unsigned nrw = w, nrh = h;
                glFitResolution(w, h, max_rw, max_rh, &nrw, &nrh);
                if (nrw != rw || nrh != rh) {
                    rw = nrw;
                    rh = nrh;
                    glResizeContext(ctx, rw, rh);
                    rebuild_tunnel_lut(rw, rh);
                }
            }
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.code == CIEL_KEY_ESCAPE || ev.ch == 'q' || ev.ch == 'Q')
                running = false;
            else if (ev.ch == ' ')
                paused = !paused;
            else if (ev.ch >= '1' && ev.ch <= '4')
                mode = ev.ch - '1';
            else if (ev.ch == 'h' || ev.ch == 'H')
                fast_mode = !fast_mode;
        } else if (ev.type == CIEL_GUI_TIMER) {
            uint32_t now = glGetTicksMs();
            GLfloat dt = (GLfloat)(now - last_tick) * 0.001f;
            if (dt > 0.1f) dt = 0.1f;
            last_tick = now;
            if (!paused)
                sim_t += dt;

            uint32_t *fb = glGetColorBuffer(ctx);
            if (mode == 0)
                render_plasma(fb, rw, rh, sim_t);
            else if (mode == 1)
                render_tunnel(fb, rw, rh, sim_t);
            else if (mode == 2)
                render_spheres(fb, rw, rh, sim_t, fast_mode ? 2u : 1u);
            else
                render_warp(fb, rw, rh, sim_t);

            frames++;
            if (now - fps_tick >= 500) {
                fps = (frames * 1000u) / (now - fps_tick);
                frames = 0;
                fps_tick = now;
            }
            char hud[96];
            snprintf(hud, sizeof(hud), "%s | %uFPS", names[mode], fps);
            glDrawText(4, 4, hud, 0xFFF4FAFFu, 0xA80A1020u);
            glDrawText(4, (int)rh - 12, "[1-4]Shader [H]Qual [Space]",
                       0xFFD0E4FAu, 0x980A1020u);
            glSwapBuffersScaled(win, w, h);
        }
    }

    free(tun_dist); free(tun_ang); free(tun_fog);
    glDestroyContext(ctx);
    ciel_gui_close(win);
    return 0;
}
