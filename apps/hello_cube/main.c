#include <GL/gl.h>
#include <ciel/api.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef struct {
    gl_context_t *ctx;
    gl_vec3_t eye;
    gl_vec3_t light_dir;
    GLfloat time;
    int sky_theme; /* 0 = Alpine Day, 1 = Golden Sunset, 2 = Synthwave */
    bool shadows;
    bool reflections;
    bool is_mirror_pass;
} scene_uniforms_t;

static inline GLfloat clamp01(GLfloat v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static inline int fast_floor_i(GLfloat x)
{
    int i = (int)x;
    return (x < (GLfloat)i) ? (i - 1) : i;
}

/* Procedural 3D Skybox (used for both background and environment reflections!) */
static uint32_t sample_skybox(gl_vec3_t d, const void *ud)
{
    const scene_uniforms_t *u = (const scene_uniforms_t *)ud;
    gl_vec3_t dir = gl_vec3_norm(d);
    GLfloat y = dir.y;
    GLfloat sun_dot = gl_vec3_dot(dir, u->light_dir);

    GLfloat r, g, b;
    if (u->sky_theme == 0) {
        /* Alpine Day */
        if (y >= 0.0f) {
            GLfloat t = clamp01(y * 1.45f);
            r = 0.62f * (1.0f - t) + 0.11f * t;
            g = 0.82f * (1.0f - t) + 0.34f * t;
            b = 0.96f * (1.0f - t) + 0.78f * t;
            /* Soft procedural clouds */
            if (y > 0.05f && y < 0.85f) {
                GLfloat invy = 1.0f / (y + 0.18f);
                GLfloat cx = dir.x * invy * 1.6f + u->time * 0.06f;
                GLfloat cz = dir.z * invy * 1.6f;
                GLfloat c = gl_fast_sin(cx) * gl_fast_cos(cz) +
                            0.5f * gl_fast_sin(cx * 2.1f + cz * 1.7f);
                if (c > 0.35f) {
                    GLfloat cf = clamp01((c - 0.35f) * 1.1f) * clamp01(y * 4.0f) * (1.0f - y * 0.7f);
                    r += (0.98f - r) * cf;
                    g += (0.98f - g) * cf;
                    b += (1.00f - b) * cf;
                }
            }
        } else {
            GLfloat t = clamp01(-y * 3.0f);
            r = 0.56f * (1.0f - t) + 0.18f * t;
            g = 0.70f * (1.0f - t) + 0.24f * t;
            b = 0.82f * (1.0f - t) + 0.32f * t;
        }
        /* Sun disc & warm halo */
        if (sun_dot > 0.92f) {
            GLfloat halo = (sun_dot - 0.92f) * 12.5f;
            halo = halo * halo;
            r = clamp01(r + halo * 0.85f);
            g = clamp01(g + halo * 0.78f);
            b = clamp01(b + halo * 0.55f);
        }
        if (sun_dot > 0.994f) {
            r = 1.0f; g = 0.99f; b = 0.90f;
        }
    } else if (u->sky_theme == 1) {
        /* Golden Sunset */
        if (y >= 0.0f) {
            GLfloat t = clamp01(y * 1.8f);
            r = 0.98f * (1.0f - t) + 0.14f * t;
            g = 0.48f * (1.0f - t) + 0.12f * t;
            b = 0.26f * (1.0f - t) + 0.34f * t;
            if (y > 0.04f) {
                GLfloat invy = 1.0f / (y + 0.15f);
                GLfloat cx = dir.x * invy * 1.9f + u->time * 0.04f;
                GLfloat cz = dir.z * invy * 1.3f;
                GLfloat c = gl_fast_sin(cx) * gl_fast_sin(cz);
                if (c > 0.30f) {
                    GLfloat cf = clamp01((c - 0.30f) * 1.2f) * (1.0f - t * 0.6f);
                    r = clamp01(r + (1.0f - r) * cf * 0.75f);
                    g = clamp01(g + (0.72f - g) * cf * 0.75f);
                    b = clamp01(b + (0.45f - b) * cf * 0.5f);
                }
            }
        } else {
            GLfloat t = clamp01(-y * 3.5f);
            r = 0.62f * (1.0f - t) + 0.12f * t;
            g = 0.30f * (1.0f - t) + 0.08f * t;
            b = 0.22f * (1.0f - t) + 0.16f * t;
        }
        if (sun_dot > 0.88f) {
            GLfloat halo = (sun_dot - 0.88f) * 8.33f;
            halo *= halo;
            r = clamp01(r + halo * 0.95f);
            g = clamp01(g + halo * 0.55f);
            b = clamp01(b + halo * 0.20f);
        }
        if (sun_dot > 0.990f) {
            r = 1.0f; g = 0.94f; b = 0.70f;
        }
    } else {
        /* Synthwave Cosmos */
        if (y >= 0.0f) {
            GLfloat t = clamp01(y * 1.7f);
            r = 0.58f * (1.0f - t) + 0.04f * t;
            g = 0.14f * (1.0f - t) + 0.05f * t;
            b = 0.52f * (1.0f - t) + 0.18f * t;
            /* Stars */
            int sx = fast_floor_i(dir.x * 64.0f);
            int sy = fast_floor_i(dir.y * 64.0f);
            int sz = fast_floor_i(dir.z * 64.0f);
            unsigned h = (unsigned)(sx * 73856093 ^ sy * 19349663 ^ sz * 83492791);
            if ((h & 255u) == 0u && y > 0.15f) {
                r = 0.95f; g = 0.97f; b = 1.0f;
            }
        } else {
            GLfloat t = clamp01(-y * 4.0f);
            r = 0.18f * (1.0f - t) + 0.04f * t;
            g = 0.08f * (1.0f - t) + 0.03f * t;
            b = 0.34f * (1.0f - t) + 0.12f * t;
        }
        if (sun_dot > 0.94f) {
            GLfloat glow = (sun_dot - 0.94f) * 16.6f;
            r = clamp01(r + glow * 0.95f);
            g = clamp01(g + glow * 0.25f);
            b = clamp01(b + glow * 0.72f);
        }
        if (sun_dot > 0.992f) {
            r = 1.0f; g = 0.82f; b = 0.35f;
        }
    }
    return gl_pack_rgba(r, g, b, 1.0f);
}

/* Glossy cube fragment shader: Phong + Blinn specular + Fresnel skybox reflection + shadow */
static uint32_t cube_frag_shader(const gl_frag_in_t *in)
{
    const scene_uniforms_t *u = (const scene_uniforms_t *)in->uniforms;
    gl_vec3_t n = gl_vec3_norm(in->normal);
    gl_vec3_t v = gl_vec3_norm(gl_vec3_sub(u->eye, in->world_pos));
    gl_vec3_t l = u->light_dir;

    /* Procedural metallic panel + subtle bevel border per face */
    GLfloat uedge = in->uv.x < 0.5f ? in->uv.x : (1.0f - in->uv.x);
    GLfloat vedge = in->uv.y < 0.5f ? in->uv.y : (1.0f - in->uv.y);
    GLfloat edge = uedge < vedge ? uedge : vedge;
    bool border = edge < 0.07f;

    GLfloat br = in->color.x;
    GLfloat bg = in->color.y;
    GLfloat bb = in->color.z;
    if (border) {
        br = br * 0.45f + 0.45f;
        bg = bg * 0.45f + 0.48f;
        bb = bb * 0.45f + 0.54f;
    } else {
        /* Subtle brushed diagonal sheen */
        GLfloat grid = (fast_floor_i(in->uv.x * 4.0f) + fast_floor_i(in->uv.y * 4.0f)) & 1 ? 0.96f : 1.04f;
        br *= grid; bg *= grid; bb *= grid;
    }

    GLfloat ndotl = gl_vec3_dot(n, l);
    if (ndotl < 0.0f) ndotl = 0.0f;

    /* Half-vector Blinn-Phong specular */
    gl_vec3_t h = gl_vec3_norm(gl_vec3_add(l, v));
    GLfloat ndoth = gl_vec3_dot(n, h);
    GLfloat spec = 0.0f;
    if (ndoth > 0.0f) {
        GLfloat s2 = ndoth * ndoth;
        GLfloat s4 = s2 * s2;
        GLfloat s8 = s4 * s4;
        spec = s8 * s8 * 0.85f; /* pow(ndoth, 16) */
    }

    GLfloat diff = 0.24f + 0.76f * ndotl;
    GLfloat r = br * diff + spec;
    GLfloat g = bg * diff + spec;
    GLfloat b = bb * diff + spec;

    /* Real-time environment reflection from the 3D Skybox (Fresnel weighted!) */
    if (u->reflections) {
        gl_vec3_t refl_dir = gl_vec3_reflect(gl_vec3_scale(v, -1.0f), n);
        uint32_t env = sample_skybox(refl_dir, u);
        GLfloat er = ((env >> 16) & 255u) * (1.0f / 255.0f);
        GLfloat eg = ((env >> 8)  & 255u) * (1.0f / 255.0f);
        GLfloat eb = (env & 255u) * (1.0f / 255.0f);
        GLfloat ndotv = gl_vec3_dot(n, v);
        if (ndotv < 0.0f) ndotv = 0.0f;
        GLfloat fresnel = 0.22f + 0.48f * (1.0f - ndotv) * (1.0f - ndotv);
        if (border) fresnel += 0.16f;
        if (fresnel > 0.78f) fresnel = 0.78f;
        r = r * (1.0f - fresnel) + er * fresnel;
        g = g * (1.0f - fresnel) + eg * fresnel;
        b = b * (1.0f - fresnel) + eb * fresnel;
    }

    GLfloat alpha = u->is_mirror_pass ? 0.34f : 1.0f;
    return gl_pack_rgba(r, g, b, alpha);
}

/* Reflective checkerboard floor with real-time PCF shadow map + skybox reflection */
static uint32_t floor_frag_shader(const gl_frag_in_t *in)
{
    const scene_uniforms_t *u = (const scene_uniforms_t *)in->uniforms;
    GLfloat wx = in->world_pos.x;
    GLfloat wz = in->world_pos.z;
    GLfloat dist2 = wx * wx + wz * wz;
    if (dist2 >= 16.6f)
        return 0u;
    int cx = fast_floor_i(wx * 1.25f);
    int cz = fast_floor_i(wz * 1.25f);
    bool dark = ((cx + cz) & 1) != 0;

    GLfloat br, bg, bb;
    if (u->sky_theme == 2) {
        br = dark ? 0.10f : 0.18f;
        bg = dark ? 0.12f : 0.26f;
        bb = dark ? 0.24f : 0.42f;
    } else {
        br = dark ? 0.24f : 0.76f;
        bg = dark ? 0.28f : 0.79f;
        bb = dark ? 0.35f : 0.84f;
    }

    GLfloat sh = (u->shadows && dist2 < 9.5f) ? glSampleShadow(u->ctx, in->world_pos, 0.008f) : 1.0f;
    GLfloat lit = 0.32f + 0.68f * sh;
    GLfloat r = br * lit;
    GLfloat g = bg * lit;
    GLfloat b = bb * lit;

    /* Subtle skybox Fresnel reflection on the polished tiles */
    if (u->reflections) {
        gl_vec3_t n = gl_vec3(0.0f, 1.0f, 0.0f);
        gl_vec3_t v = gl_vec3_norm(gl_vec3_sub(u->eye, in->world_pos));
        gl_vec3_t refl = gl_vec3_reflect(gl_vec3_scale(v, -1.0f), n);
        uint32_t env = sample_skybox(refl, u);
        GLfloat er = ((env >> 16) & 255u) * (1.0f / 255.0f);
        GLfloat eg = ((env >> 8)  & 255u) * (1.0f / 255.0f);
        GLfloat eb = (env & 255u) * (1.0f / 255.0f);
        GLfloat fres = 0.16f + 0.22f * (1.0f - clamp01(v.y));
        r = r * (1.0f - fres) + er * fres * (0.45f + 0.55f * sh);
        g = g * (1.0f - fres) + eg * fres * (0.45f + 0.55f * sh);
        b = b * (1.0f - fres) + eb * fres * (0.45f + 0.55f * sh);
    }

    /* Soft circular vignette fade into horizon */
    GLfloat alpha = 1.0f - clamp01((dist2 - 7.5f) * 0.11f);
    return gl_pack_rgba(r, g, b, alpha);
}

/* 24-vertex unit cube with per-face normals, UVs and rich jewel-tone colors */
static const gl_vertex_t cube_verts[24] = {
    /* +Z Front (Cobalt Blue) */
    {{-0.85f,-0.85f, 0.85f}, { 0, 0, 1}, {0,1}, 0xFF2B7CE9},
    {{ 0.85f,-0.85f, 0.85f}, { 0, 0, 1}, {1,1}, 0xFF2B7CE9},
    {{ 0.85f, 0.85f, 0.85f}, { 0, 0, 1}, {1,0}, 0xFF59A5FF},
    {{-0.85f, 0.85f, 0.85f}, { 0, 0, 1}, {0,0}, 0xFF59A5FF},
    /* -Z Back (Emerald) */
    {{ 0.85f,-0.85f,-0.85f}, { 0, 0,-1}, {0,1}, 0xFF1EB974},
    {{-0.85f,-0.85f,-0.85f}, { 0, 0,-1}, {1,1}, 0xFF1EB974},
    {{-0.85f, 0.85f,-0.85f}, { 0, 0,-1}, {1,0}, 0xFF5CE2A0},
    {{ 0.85f, 0.85f,-0.85f}, { 0, 0,-1}, {0,0}, 0xFF5CE2A0},
    /* +X Right (Crimson) */
    {{ 0.85f,-0.85f, 0.85f}, { 1, 0, 0}, {0,1}, 0xFFE03D4C},
    {{ 0.85f,-0.85f,-0.85f}, { 1, 0, 0}, {1,1}, 0xFFE03D4C},
    {{ 0.85f, 0.85f,-0.85f}, { 1, 0, 0}, {1,0}, 0xFFFF7A85},
    {{ 0.85f, 0.85f, 0.85f}, { 1, 0, 0}, {0,0}, 0xFFFF7A85},
    /* -X Left (Amber Gold) */
    {{-0.85f,-0.85f,-0.85f}, {-1, 0, 0}, {0,1}, 0xFFE89B1E},
    {{-0.85f,-0.85f, 0.85f}, {-1, 0, 0}, {1,1}, 0xFFE89B1E},
    {{-0.85f, 0.85f, 0.85f}, {-1, 0, 0}, {1,0}, 0xFFFFC95C},
    {{-0.85f, 0.85f,-0.85f}, {-1, 0, 0}, {0,0}, 0xFFFFC95C},
    /* +Y Top (Violet) */
    {{-0.85f, 0.85f, 0.85f}, { 0, 1, 0}, {0,1}, 0xFF8C52E8},
    {{ 0.85f, 0.85f, 0.85f}, { 0, 1, 0}, {1,1}, 0xFF8C52E8},
    {{ 0.85f, 0.85f,-0.85f}, { 0, 1, 0}, {1,0}, 0xFFB88CFF},
    {{-0.85f, 0.85f,-0.85f}, { 0, 1, 0}, {0,0}, 0xFFB88CFF},
    /* -Y Bottom (Teal) */
    {{-0.85f,-0.85f,-0.85f}, { 0,-1, 0}, {0,1}, 0xFF1AA6B8},
    {{ 0.85f,-0.85f,-0.85f}, { 0,-1, 0}, {1,1}, 0xFF1AA6B8},
    {{ 0.85f,-0.85f, 0.85f}, { 0,-1, 0}, {1,0}, 0xFF56D8E8},
    {{-0.85f,-0.85f, 0.85f}, { 0,-1, 0}, {0,0}, 0xFF56D8E8},
};

static const uint16_t cube_indices[36] = {
     0, 1, 2,  0, 2, 3,
     4, 5, 6,  4, 6, 7,
     8, 9,10,  8,10,11,
    12,13,14, 12,14,15,
    16,17,18, 16,18,19,
    20,21,22, 20,22,23
};

static const gl_vertex_t floor_verts[4] = {
    {{-4.2f, -1.35f,  4.2f}, {0, 1, 0}, {0, 1}, 0xFFFFFFFF},
    {{ 4.2f, -1.35f,  4.2f}, {0, 1, 0}, {1, 1}, 0xFFFFFFFF},
    {{ 4.2f, -1.35f, -4.2f}, {0, 1, 0}, {1, 0}, 0xFFFFFFFF},
    {{-4.2f, -1.35f, -4.2f}, {0, 1, 0}, {0, 0}, 0xFFFFFFFF},
};
static const uint16_t floor_indices[6] = { 0, 1, 2, 0, 2, 3 };

int main(void)
{
    unsigned w = 480, h = 360;
    bool low_mem = glIsLowMemory();
    if (low_mem) {
        w = 340;
        h = 260;
    }
    int win = ciel_gui_open("Hello Cube", w, h);
    if (win < 0)
        return 1;
    ciel_gui_size_t sz = {w, h};
    ciel_gui_surface_size(win, &sz);
    if (sz.width && sz.height) {
        w = sz.width;
        h = sz.height;
    }
    bool hires = false;
    unsigned rw = hires ? w : (low_mem ? 180u : 240u);
    unsigned rh = hires ? h : (low_mem ? 136u : 180u);
    gl_context_t *ctx = glCreateContext(rw, rh, GL_CTX_DEPTH | GL_CTX_SHADOW_128);
    if (!ctx) {
        ciel_gui_close(win);
        return 1;
    }
    ciel_gui_timer(win, 28);

    GLfloat cam_yaw = 0.55f, cam_pitch = 0.34f, cam_dist = 4.5f;
    GLfloat rot_y = 25.0f, rot_x = 18.0f, sim_time = 0.0f;
    bool paused = false, shadows = true, reflections = true, wireframe = false;
    int sky_theme = 0;
    bool dragging = false;
    int drag_x = 0, drag_y = 0;

    uint32_t last_tick = glGetTicksMs(), fps_tick = last_tick;
    unsigned frames = 0, fps = 0;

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
                rw = hires ? w : (w / 2u);
                rh = hires ? h : (h / 2u);
                glResizeContext(ctx, rw, rh);
            }
        } else if (ev.type == CIEL_GUI_MOUSE) {
            if ((int32_t)ev.ch != 0) {
                cam_dist += ((int32_t)ev.ch > 0) ? -0.35f : 0.35f;
                if (cam_dist < 2.6f) cam_dist = 2.6f;
                if (cam_dist > 8.0f) cam_dist = 8.0f;
            } else if (ev.code & CIEL_GUI_MOUSE_LEFT) {
                if (!dragging) {
                    dragging = true;
                    drag_x = ev.x;
                    drag_y = ev.y;
                } else {
                    cam_yaw   -= (GLfloat)(ev.x - drag_x) * 0.012f;
                    cam_pitch += (GLfloat)(ev.y - drag_y) * 0.010f;
                    if (cam_pitch < -0.10f) cam_pitch = -0.10f;
                    if (cam_pitch >  1.25f) cam_pitch =  1.25f;
                    drag_x = ev.x;
                    drag_y = ev.y;
                }
            } else {
                dragging = false;
            }
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.code == CIEL_KEY_ESCAPE || ev.ch == 'q' || ev.ch == 'Q')
                running = false;
            else if (ev.ch == ' ')
                paused = !paused;
            else if (ev.ch == 's' || ev.ch == 'S')
                shadows = !shadows;
            else if (ev.ch == 'r' || ev.ch == 'R')
                reflections = !reflections;
            else if (ev.ch == 'b' || ev.ch == 'B')
                sky_theme = (sky_theme + 1) % 3;
            else if (ev.ch == 'w' || ev.ch == 'W')
                wireframe = !wireframe;
            else if (ev.ch == 'h' || ev.ch == 'H') {
                hires = !hires;
                rw = hires ? w : (w / 2u);
                rh = hires ? h : (h / 2u);
                glResizeContext(ctx, rw, rh);
            }
            else if (ev.ch == '+' || ev.ch == '=') {
                if (cam_dist > 2.6f) cam_dist -= 0.35f;
            } else if (ev.ch == '-') {
                if (cam_dist < 8.0f) cam_dist += 0.35f;
            }
        } else if (ev.type == CIEL_GUI_TIMER) {
            uint32_t now = glGetTicksMs();
            GLfloat dt = (GLfloat)(now - last_tick) * 0.001f;
            if (dt > 0.1f) dt = 0.1f;
            last_tick = now;
            if (!paused) {
                sim_time += dt;
                rot_y += dt * 48.0f;
                rot_x += dt * 29.0f;
                if (!dragging)
                    cam_yaw += dt * 0.16f;
            }

            GLfloat bob = gl_fast_sin(sim_time * 1.9f) * 0.14f;
            gl_vec3_t target = gl_vec3(0.0f, -0.15f, 0.0f);
            GLfloat cp = gl_fast_cos(cam_pitch);
            gl_vec3_t eye = gl_vec3(
                target.x + cam_dist * cp * gl_fast_sin(cam_yaw),
                target.y + cam_dist * gl_fast_sin(cam_pitch),
                target.z + cam_dist * cp * gl_fast_cos(cam_yaw));

            gl_vec3_t cam_fwd   = gl_vec3_norm(gl_vec3_sub(target, eye));
            gl_vec3_t cam_right = gl_vec3_norm(gl_vec3_cross(cam_fwd, gl_vec3(0.0f, 1.0f, 0.0f)));
            gl_vec3_t cam_up    = gl_vec3_cross(cam_right, cam_fwd);

            gl_vec3_t light_dir = (sky_theme == 1)
                ? gl_vec3_norm(gl_vec3(-0.62f, 0.38f, -0.68f))
                : gl_vec3_norm(gl_vec3(0.48f, 0.78f, 0.42f));

            scene_uniforms_t uni = {
                .ctx = ctx,
                .eye = eye,
                .light_dir = light_dir,
                .time = sim_time,
                .sky_theme = sky_theme,
                .shadows = shadows,
                .reflections = reflections,
                .is_mirror_pass = false,
            };

            /* 1. Shadow Map Depth Pass from light point of view */
            if (shadows) {
                gl_mat4_t lproj = gl_mat4_ortho(-2.6f, 2.6f, -2.6f, 2.6f, 0.5f, 11.0f);
                gl_mat4_t lview = gl_mat4_lookat(gl_vec3_scale(light_dir, 5.2f),
                                                 gl_vec3(0.0f, -0.4f, 0.0f),
                                                 gl_vec3(0.0f, 1.0f, 0.0f));
                gl_mat4_t lvp = gl_mat4_mul(lproj, lview);
                glBeginShadowPass(&lvp);
                glEnable(GL_CULL_FACE);
                glCullFace(GL_BACK);
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glTranslatef(0.0f, 0.15f + bob, 0.0f);
                glRotatef(rot_y, 0.0f, 1.0f, 0.0f);
                glRotatef(rot_x, 1.0f, 0.0f, 0.0f);
                glDrawMesh(cube_verts, 24, cube_indices, 36);
                glEndShadowPass();
            }

            /* 2. Render 3D Skybox Background + Clear Depth */
            glClear(GL_DEPTH_BUFFER_BIT);
            GLfloat fovy = 52.0f;
            GLfloat tan_half = gl_fast_sin(fovy * 0.5f * 0.01745329f) /
                               gl_fast_cos(fovy * 0.5f * 0.01745329f);
            glDrawSkybox(sample_skybox, &uni, cam_right, cam_up, cam_fwd, tan_half);

            glEnable(GL_DEPTH_TEST);
            glEnable(GL_CULL_FACE);
            if (wireframe) glEnable(GL_WIREFRAME); else glDisable(GL_WIREFRAME);

            glMatrixMode(GL_PROJECTION);
            glLoadIdentity();
            glPerspective(fovy, (GLfloat)w / (GLfloat)h, 0.2f, 40.0f);
            gl_mat4_t view = gl_mat4_lookat(eye, target, gl_vec3(0.0f, 1.0f, 0.0f));
            gl_mat4_t proj;
            glGetMatrixf(GL_PROJECTION, proj.m);
            gl_mat4_t vp = gl_mat4_mul(proj, view);
            glLoadMatrixf(vp.m);

            /* 3. Reflective Checkerboard Floor (with real-time PCF shadows!) */
            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            glEnable(GL_BLEND);
            glDepthMask(GL_TRUE);
            glCullFace(GL_BACK);
            glUseFragmentShader(floor_frag_shader, &uni);
            glDrawMesh(floor_verts, 4, floor_indices, 6);

            /* 4. Planar Mirror Reflection of the Cube on the Glossy Floor */
            if (reflections && !wireframe) {
                uni.is_mirror_pass = true;
                glDepthMask(GL_FALSE);
                glDisable(GL_DEPTH_TEST);
                glCullFace(GL_FRONT); /* mirrored winding flips front/back */
                glEnable(GL_BLEND);
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glTranslatef(0.0f, -2.70f - (0.15f + bob), 0.0f);
                glScalef(1.0f, -1.0f, 1.0f);
                glRotatef(rot_y, 0.0f, 1.0f, 0.0f);
                glRotatef(rot_x, 1.0f, 0.0f, 0.0f);
                glUseFragmentShader(cube_frag_shader, &uni);
                glDrawMesh(cube_verts, 24, cube_indices, 36);
                uni.is_mirror_pass = false;
            }

            /* 5. Main Rotating 3D Cube (Phong + Blinn Specular + Skybox Fresnel Reflection!) */
            glEnable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
            glCullFace(GL_BACK);
            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            glTranslatef(0.0f, 0.15f + bob, 0.0f);
            glRotatef(rot_y, 0.0f, 1.0f, 0.0f);
            glRotatef(rot_x, 1.0f, 0.0f, 0.0f);
            glUseFragmentShader(cube_frag_shader, &uni);
            glDrawMesh(cube_verts, 24, cube_indices, 36);
            glUseFragmentShader(NULL, NULL);

            /* HUD */
            frames++;
            if (now - fps_tick >= 500) {
                fps = (frames * 1000u) / (now - fps_tick);
                frames = 0;
                fps_tick = now;
            }
            static const char *const sky_names[3] = {"Day", "Sunset", "Synth"};
            char hud[112];
            snprintf(hud, sizeof(hud), "3D %uFPS %s S:%s R:%s",
                     fps, sky_names[sky_theme],
                     shadows ? "ON" : "OFF", reflections ? "ON" : "OFF");
            glDrawText(4, 4, hud, 0xFFF4F8FFu, 0xA80A1020u);
            glDrawText(4, (int)rh - 12, "Drag [B]Sky [S]Sh [R]Refl [H]",
                       0xFFD0E0FAu, 0x980A1020u);
            glSwapBuffersScaled(win, w, h);
        }
    }

    glDestroyContext(ctx);
    ciel_gui_close(win);
    return 0;
}
