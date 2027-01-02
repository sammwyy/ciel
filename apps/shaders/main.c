#include <GL/gl.h>
#include <ciel/api.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    GLfloat time;
    int mode; /* 0 = Plasma, 1 = Neon Tunnel, 2 = Raymarched Chrome Spheres, 3 = Hyperdrive Warp */
    GLfloat bx[3], by[3], bz[3];
} shader_uni_t;

static inline GLfloat clamp01(GLfloat v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

/* 1. Demoscene Plasma Waves */
static uint32_t shader_plasma(int x, int y, int w, int h, const void *ud)
{
    const shader_uni_t *u = (const shader_uni_t *)ud;
    GLfloat fx = ((GLfloat)x / (GLfloat)w - 0.5f) * 6.0f;
    GLfloat fy = ((GLfloat)y / (GLfloat)h - 0.5f) * 6.0f;
    GLfloat t = u->time;
    GLfloat v = gl_fast_sin(fx + t * 1.4f);
    v += gl_fast_sin((fy + t) * 1.3f);
    v += gl_fast_sin((fx + fy + t * 0.9f) * 1.1f);
    GLfloat cx = fx + 1.5f * gl_fast_sin(t * 0.5f);
    GLfloat cy = fy + 1.5f * gl_fast_cos(t * 0.6f);
    v += gl_fast_sin(gl_fast_sqrt(cx * cx + cy * cy + 0.5f) * 2.4f - t * 2.1f);
    GLfloat r = 0.5f + 0.5f * gl_fast_sin(v * 1.25f);
    GLfloat g = 0.5f + 0.5f * gl_fast_sin(v * 1.25f + 2.094f);
    GLfloat b = 0.5f + 0.5f * gl_fast_sin(v * 1.25f + 4.188f);
    return gl_pack_rgba(r, g, b, 1.0f);
}

/* 2. 3D Perspective Neon Warp Tunnel */
static uint32_t shader_tunnel(int x, int y, int w, int h, const void *ud)
{
    const shader_uni_t *u = (const shader_uni_t *)ud;
    GLfloat dx = ((GLfloat)x - (GLfloat)w * 0.5f) / (GLfloat)h * 2.0f;
    GLfloat dy = ((GLfloat)y - (GLfloat)h * 0.5f) / (GLfloat)h * 2.0f;
    dx += 0.16f * gl_fast_sin(u->time * 0.9f);
    dy += 0.12f * gl_fast_cos(u->time * 1.1f);
    GLfloat r2 = dx * dx + dy * dy + 0.002f;
    GLfloat dist = gl_fast_sqrt(r2);
    GLfloat z = 0.62f / dist + u->time * 1.9f;
    GLfloat ang = (GLfloat)atan2((double)dy, (double)dx) * (6.0f / 3.1415926f) + u->time * 0.7f;
    int iz = (int)floor((double)(z * 2.0f));
    int ia = (int)floor((double)ang);
    bool cell = ((iz + ia) & 1) != 0;
    GLfloat fog = clamp01(dist * 1.55f);
    GLfloat ring = 0.5f + 0.5f * gl_fast_sin(z * 3.2f);
    GLfloat cr = (cell ? 0.14f + 0.72f * ring : 0.06f) * fog;
    GLfloat cg = (cell ? 0.85f * (1.0f - ring * 0.45f) : 0.18f + 0.35f * ring) * fog;
    GLfloat cb = (cell ? 0.98f : 0.42f + 0.45f * ring) * fog;
    /* Bright core glow */
    GLfloat core = clamp01(0.10f / (dist + 0.04f) - 0.15f);
    return gl_pack_rgba(clamp01(cr + core), clamp01(cg + core * 0.85f), clamp01(cb + core), 1.0f);
}

/* 3. Real-time Raytraced Chrome Spheres with Checkerboard Floor & Reflections! */
static uint32_t shader_spheres(int x, int y, int w, int h, const void *ud)
{
    const shader_uni_t *u = (const shader_uni_t *)ud;
    GLfloat aspect = (GLfloat)w / (GLfloat)(h > 0 ? h : 1);
    GLfloat nx = (((GLfloat)x + 0.5f) / (GLfloat)w * 2.0f - 1.0f) * aspect;
    GLfloat ny = 1.0f - ((GLfloat)y + 0.5f) / (GLfloat)h * 2.0f;
    gl_vec3_t ro = gl_vec3(0.0f, 0.35f, 3.3f);
    gl_vec3_t rd = gl_vec3_norm(gl_vec3(nx * 0.65f, ny * 0.65f - 0.08f, -1.0f));
    gl_vec3_t ldir = gl_vec3_norm(gl_vec3(0.55f, 0.82f, 0.45f));

    GLfloat best_t = 1e9f;
    int hit = -1;
    for (int i = 0; i < 3; i++) {
        gl_vec3_t oc = gl_vec3(ro.x - u->bx[i], ro.y - u->by[i], ro.z - u->bz[i]);
        GLfloat b = gl_vec3_dot(oc, rd);
        GLfloat c = gl_vec3_dot(oc, oc) - 0.58f * 0.58f;
        GLfloat disc = b * b - c;
        if (disc > 0.0f) {
            GLfloat t = -b - gl_fast_sqrt(disc);
            if (t > 0.05f && t < best_t) {
                best_t = t;
                hit = i;
            }
        }
    }

    if (hit >= 0) {
        gl_vec3_t p = gl_vec3_add(ro, gl_vec3_scale(rd, best_t));
        gl_vec3_t n = gl_vec3_norm(gl_vec3(p.x - u->bx[hit], p.y - u->by[hit], p.z - u->bz[hit]));
        gl_vec3_t rf = gl_vec3_reflect(rd, n);
        /* Sky/floor reflection color */
        GLfloat er, eg, eb;
        if (rf.y < -0.02f) {
            GLfloat ft = (-0.95f - p.y) / rf.y;
            GLfloat fx = p.x + rf.x * ft;
            GLfloat fz = p.z + rf.z * ft;
            bool ck = (((int)floor((double)(fx * 1.4f)) + (int)floor((double)(fz * 1.4f))) & 1) != 0;
            er = ck ? 0.15f : 0.78f;
            eg = ck ? 0.22f : 0.84f;
            eb = ck ? 0.35f : 0.92f;
        } else {
            GLfloat sy = clamp01(rf.y * 1.6f);
            er = 0.70f * (1.0f - sy) + 0.10f * sy;
            eg = 0.84f * (1.0f - sy) + 0.28f * sy;
            eb = 0.98f * (1.0f - sy) + 0.78f * sy;
        }
        static const GLfloat tint[3][3] = {
            {0.95f, 0.35f, 0.42f},
            {0.32f, 0.92f, 0.65f},
            {0.36f, 0.65f, 1.00f},
        };
        GLfloat diff = gl_vec3_dot(n, ldir);
        if (diff < 0.0f) diff = 0.0f;
        GLfloat sp = gl_vec3_dot(rf, ldir);
        GLfloat spec = 0.0f;
        if (sp > 0.0f) {
            GLfloat s2 = sp * sp;
            GLfloat s4 = s2 * s2;
            spec = s4 * s4 * 1.15f;
        }
        GLfloat r = tint[hit][0] * (0.20f + 0.45f * diff) + er * 0.48f + spec;
        GLfloat g = tint[hit][1] * (0.20f + 0.45f * diff) + eg * 0.48f + spec;
        GLfloat b = tint[hit][2] * (0.20f + 0.45f * diff) + eb * 0.48f + spec;
        return gl_pack_rgba(r, g, b, 1.0f);
    }

    /* Checkered floor with sphere drop shadows */
    if (rd.y < -0.01f) {
        GLfloat t = (-0.95f - ro.y) / rd.y;
        if (t > 0.0f && t < 35.0f) {
            GLfloat fx = ro.x + rd.x * t;
            GLfloat fz = ro.z + rd.z * t;
            bool ck = (((int)floor((double)(fx * 1.4f)) + (int)floor((double)(fz * 1.4f))) & 1) != 0;
            GLfloat sh = 1.0f;
            for (int i = 0; i < 3; i++) {
                GLfloat sx = fx - u->bx[i];
                GLfloat sz = fz - u->bz[i];
                GLfloat d2 = sx * sx + sz * sz;
                if (d2 < 0.72f)
                    sh *= (0.38f + 0.62f * (d2 / 0.72f));
            }
            GLfloat fog = clamp01(1.0f - t * 0.045f);
            GLfloat br = (ck ? 0.16f : 0.72f) * sh;
            GLfloat bg = (ck ? 0.20f : 0.76f) * sh;
            GLfloat bb = (ck ? 0.30f : 0.84f) * sh;
            return gl_pack_rgba(br * fog + 0.45f * (1.0f - fog),
                                bg * fog + 0.65f * (1.0f - fog),
                                bb * fog + 0.88f * (1.0f - fog), 1.0f);
        }
    }

    /* Sky backdrop */
    GLfloat sy = clamp01(rd.y * 1.7f + 0.15f);
    return gl_pack_rgba(0.55f * (1.0f - sy) + 0.08f * sy,
                        0.76f * (1.0f - sy) + 0.24f * sy,
                        0.95f * (1.0f - sy) + 0.68f * sy, 1.0f);
}

/* 4. Cosmic Nebula + Polar Rings */
static uint32_t shader_nebula(int x, int y, int w, int h, const void *ud)
{
    const shader_uni_t *u = (const shader_uni_t *)ud;
    GLfloat dx = ((GLfloat)x - (GLfloat)w * 0.5f) / (GLfloat)h * 2.0f;
    GLfloat dy = ((GLfloat)y - (GLfloat)h * 0.5f) / (GLfloat)h * 2.0f;
    GLfloat d = gl_fast_sqrt(dx * dx + dy * dy + 0.001f);
    GLfloat a = (GLfloat)atan2((double)dy, (double)dx);
    GLfloat t = u->time;
    GLfloat wave = gl_fast_sin(d * 10.0f - t * 3.2f + gl_fast_sin(a * 4.0f + t));
    GLfloat swirl = gl_fast_cos(a * 5.0f + d * 6.0f - t * 1.8f);
    GLfloat glow = clamp01(0.28f / (d + 0.12f));
    GLfloat r = clamp01(0.18f + 0.42f * (0.5f + 0.5f * wave) + glow * 0.65f);
    GLfloat g = clamp01(0.08f + 0.34f * (0.5f + 0.5f * swirl) + glow * 0.45f);
    GLfloat b = clamp01(0.28f + 0.62f * (0.5f + 0.5f * (wave * swirl)) + glow * 0.85f);
    return gl_pack_rgba(r, g, b, 1.0f);
}

int main(void)
{
    unsigned w = 440, h = 330;
    bool low_mem = glIsLowMemory();
    if (low_mem) {
        w = 320;
        h = 240;
    }
    int win = ciel_gui_open("Shader Toy", w, h);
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
    ciel_gui_timer(win, 30);

    shader_uni_t u = { .time = 0.0f, .mode = 0 };
    bool paused = false;
    unsigned step = 2u; /* 1 = full res HD, 2 = fast 2x2 */
    uint32_t last_tick = glGetTicksMs(), fps_tick = last_tick;
    unsigned frames = 0, fps = 0;

    static const gl_screen_shader_t fns[4] = {
        shader_plasma, shader_tunnel, shader_spheres, shader_nebula
    };
    static const char *const names[4] = {
        "Plasma Waves", "Neon Tunnel", "Raytraced Spheres", "Cosmic Nebula"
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
            if (!ciel_gui_surface_size(win, &nsz) && nsz.width >= 120 && nsz.height >= 90) {
                w = nsz.width;
                h = nsz.height;
                glResizeContext(ctx, w, h);
            }
        } else if (ev.type == CIEL_GUI_MOUSE && (ev.code & CIEL_GUI_MOUSE_LEFT)) {
            u.mode = (u.mode + 1) % 4;
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.code == CIEL_KEY_ESCAPE || ev.ch == 'q' || ev.ch == 'Q')
                running = false;
            else if (ev.ch == ' ')
                paused = !paused;
            else if (ev.ch >= '1' && ev.ch <= '4')
                u.mode = ev.ch - '1';
            else if (ev.code == CIEL_KEY_LEFT)
                u.mode = (u.mode + 3) % 4;
            else if (ev.code == CIEL_KEY_RIGHT)
                u.mode = (u.mode + 1) % 4;
            else if (ev.ch == 'h' || ev.ch == 'H')
                step = (step == 1u) ? 2u : 1u;
        } else if (ev.type == CIEL_GUI_TIMER) {
            uint32_t now = glGetTicksMs();
            GLfloat dt = (GLfloat)(now - last_tick) * 0.001f;
            if (dt > 0.1f) dt = 0.1f;
            last_tick = now;
            if (!paused)
                u.time += dt;
            for (int i = 0; i < 3; i++) {
                GLfloat a = u.time * 1.15f + (GLfloat)i * 2.094395f;
                u.bx[i] = gl_fast_cos(a) * 1.15f;
                u.by[i] = -0.10f + 0.35f * gl_fast_sin(u.time * 1.8f + (GLfloat)i * 1.7f);
                u.bz[i] = gl_fast_sin(a) * 0.95f - 0.15f;
            }

            glRunFullscreenShader(fns[u.mode], &u, step);

            frames++;
            if (now - fps_tick >= 500) {
                fps = (frames * 1000u) / (now - fps_tick);
                frames = 0;
                fps_tick = now;
            }
            char hud[96];
            snprintf(hud, sizeof(hud), "libgl | %s | %u FPS | %s",
                     names[u.mode], fps, step == 1 ? "HD" : "Fast");
            glDrawText(8, 8, hud, 0xFFF4F8FFu, 0xAA060A16u);
            glDrawText(8, (int)h - 15, "[1-4]/Click:Shader  [H]Res  [Space]Pause",
                       0xFFC8D8F4u, 0x96060A16u);
            glSwapBuffers(win);
        }
    }

    glDestroyContext(ctx);
    ciel_gui_close(win);
    return 0;
}
