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

/* Fast inline sky environment lookup for reflections (zero sin/cos/rsqrt!) */
static inline void sample_sky_env(GLfloat y, GLfloat sun_dot, int theme,
                                  GLfloat *or_, GLfloat *og, GLfloat *ob)
{
    GLfloat r, g, b;
    if (theme == 0) {
        GLfloat t = clamp01(y * 1.45f);
        r = 0.62f * (1.0f - t) + 0.11f * t;
        g = 0.82f * (1.0f - t) + 0.34f * t;
        b = 0.96f * (1.0f - t) + 0.78f * t;
    } else if (theme == 1) {
        GLfloat t = clamp01(y * 1.8f);
        r = 0.98f * (1.0f - t) + 0.14f * t;
        g = 0.48f * (1.0f - t) + 0.12f * t;
        b = 0.26f * (1.0f - t) + 0.34f * t;
    } else {
        GLfloat t = clamp01(y * 1.7f);
        r = 0.58f * (1.0f - t) + 0.04f * t;
        g = 0.14f * (1.0f - t) + 0.05f * t;
        b = 0.52f * (1.0f - t) + 0.18f * t;
    }
    if (sun_dot > 0.90f) {
        GLfloat h = (sun_dot - 0.90f) * 8.0f;
        r = clamp01(r + h * 0.75f);
        g = clamp01(g + h * 0.55f);
        b = clamp01(b + h * 0.35f);
    }
    *or_ = r; *og = g; *ob = b;
}

/* Glossy cube fragment shader: Phong + Blinn specular + Fresnel skybox reflection */
static uint32_t cube_frag_shader(const gl_frag_in_t *in)
{
    const scene_uniforms_t *u = (const scene_uniforms_t *)in->uniforms;
    /* Cube faces are flat: interpolated normal is already near unit length */
    gl_vec3_t n = in->normal;
    GLfloat vx = u->eye.x - in->world_pos.x;
    GLfloat vy = u->eye.y - in->world_pos.y;
    GLfloat vz = u->eye.z - in->world_pos.z;
    GLfloat inv_v = gl_fast_inv_sqrt(vx * vx + vy * vy + vz * vz);
    vx *= inv_v; vy *= inv_v; vz *= inv_v;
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
    } else if (((int)(in->uv.x * 4.0f) + (int)(in->uv.y * 4.0f)) & 1) {
        br *= 0.94f; bg *= 0.94f; bb *= 0.94f;
    }

    GLfloat ndotl = n.x * l.x + n.y * l.y + n.z * l.z;
    if (ndotl < 0.0f) ndotl = 0.0f;

    GLfloat ndotv = n.x * vx + n.y * vy + n.z * vz;
    if (ndotv < 0.0f) ndotv = 0.0f;
    GLfloat rx = 2.0f * ndotv * n.x - vx;
    GLfloat ry = 2.0f * ndotv * n.y - vy;
    GLfloat rz = 2.0f * ndotv * n.z - vz;
    GLfloat rdotl = rx * l.x + ry * l.y + rz * l.z;
    GLfloat spec = 0.0f;
    if (rdotl > 0.0f) {
        GLfloat s2 = rdotl * rdotl;
        GLfloat s4 = s2 * s2;
        spec = s4 * s4 * 0.80f;
    }

    GLfloat diff = 0.26f + 0.74f * ndotl;
    GLfloat r = br * diff + spec;
    GLfloat g = bg * diff + spec;
    GLfloat b = bb * diff + spec;

    /* Real-time environment reflection from the 3D Skybox (Fresnel weighted!) */
    if (u->reflections) {
        GLfloat er, eg, eb;
        sample_sky_env(ry, rdotl, u->sky_theme, &er, &eg, &eb);
        GLfloat omv = 1.0f - ndotv;
        GLfloat fresnel = 0.22f + 0.46f * omv * omv;
        if (border) fresnel += 0.14f;
        if (fresnel > 0.76f) fresnel = 0.76f;
        GLfloat invf = 1.0f - fresnel;
        r = r * invf + er * fresnel;
        g = g * invf + eg * fresnel;
        b = b * invf + eb * fresnel;
    }

    GLfloat alpha = u->is_mirror_pass ? 0.34f : 1.0f;
    return gl_pack_rgba(r, g, b, alpha);
}

/* Fast scanline ray-plane reflective floor: constant t & Fresnel per row, linear wx/wz stepping! */
static void render_floor_fast(gl_context_t *ctx, const scene_uniforms_t *u,
                              gl_vec3_t cam_right, gl_vec3_t cam_up, gl_vec3_t cam_fwd,
                              GLfloat tan_half, GLfloat aspect)
{
    uint32_t *fb = glGetColorBuffer(ctx);
    unsigned w = glGetWidth(ctx), h = glGetHeight(ctx);
    if (!fb || !w || !h)
        return;
    GLfloat scale_x = tan_half * aspect;
    GLfloat inv_w = 2.0f / (GLfloat)w;
    GLfloat inv_h = 2.0f / (GLfloat)h;
    GLfloat floor_y = -1.35f;
    GLfloat dy_eye = floor_y - u->eye.y;
    if (dy_eye >= -0.02f)
        return;

    GLfloat dark_r = (u->sky_theme == 2) ? 0.10f : 0.24f;
    GLfloat dark_g = (u->sky_theme == 2) ? 0.12f : 0.28f;
    GLfloat dark_b = (u->sky_theme == 2) ? 0.24f : 0.35f;
    GLfloat lite_r = (u->sky_theme == 2) ? 0.18f : 0.76f;
    GLfloat lite_g = (u->sky_theme == 2) ? 0.26f : 0.79f;
    GLfloat lite_b = (u->sky_theme == 2) ? 0.42f : 0.84f;

    for (unsigned y = 0; y < h; y++) {
        GLfloat ndcy = (1.0f - ((GLfloat)y + 0.5f) * inv_h) * tan_half;
        GLfloat rdy = cam_fwd.y + cam_up.y * ndcy;
        if (rdy >= -0.004f)
            continue;
        GLfloat t = dy_eye / rdy;
        if (t <= 0.2f || t > 26.0f)
            continue;
        GLfloat sx0 = (0.5f * inv_w - 1.0f) * scale_x;
        GLfloat rdx0 = cam_fwd.x + cam_up.x * ndcy + cam_right.x * sx0;
        GLfloat rdz0 = cam_fwd.z + cam_up.z * ndcy + cam_right.z * sx0;
        GLfloat wx = u->eye.x + rdx0 * t;
        GLfloat wz = u->eye.z + rdz0 * t;
        GLfloat dwx = cam_right.x * (inv_w * scale_x * t);
        GLfloat dwz = cam_right.z * (inv_w * scale_x * t);

        /* Row-constant Fresnel sky reflection */
        GLfloat er = 0.0f, eg = 0.0f, eb = 0.0f, fres = 0.0f, invf = 1.0f;
        if (u->reflections) {
            GLfloat ry = clamp01(-rdy);
            sample_sky_env(ry, 0.0f, u->sky_theme, &er, &eg, &eb);
            fres = 0.16f + 0.22f * (1.0f - ry);
            invf = 1.0f - fres;
        }

        uint32_t *row = fb + y * w;
        for (unsigned x = 0; x < w; x++, wx += dwx, wz += dwz) {
            GLfloat dist2 = wx * wx + wz * wz;
            if (dist2 >= 16.6f)
                continue;
            int cx = fast_floor_i(wx * 1.25f);
            int cz = fast_floor_i(wz * 1.25f);
            bool dark = ((cx + cz) & 1) != 0;
            GLfloat br = dark ? dark_r : lite_r;
            GLfloat bg = dark ? dark_g : lite_g;
            GLfloat bb = dark ? dark_b : lite_b;

            GLfloat sh = (u->shadows && dist2 < 6.8f)
                             ? glSampleShadow(u->ctx, gl_vec3(wx, floor_y, wz), 0.008f)
                             : 1.0f;
            GLfloat lit = 0.32f + 0.68f * sh;
            GLfloat r = br * lit;
            GLfloat g = bg * lit;
            GLfloat b = bb * lit;
            if (u->reflections) {
                GLfloat fsh = fres * (0.45f + 0.55f * sh);
                r = r * invf + er * fsh;
                g = g * invf + eg * fsh;
                b = b * invf + eb * fsh;
            }
            if (dist2 <= 7.5f) {
                row[x] = gl_pack_rgba(r, g, b, 1.0f);
            } else {
                GLfloat alpha = 1.0f - clamp01((dist2 - 7.5f) * 0.11f);
                row[x] = gl_blend_argb(row[x], gl_pack_rgba(r, g, b, alpha));
            }
        }
    }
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

static void unpack_rgb(uint32_t c, GLfloat *r, GLfloat *g, GLfloat *b)
{
    *r = ((c >> 16) & 255u) * (1.0f / 255.0f);
    *g = ((c >> 8)  & 255u) * (1.0f / 255.0f);
    *b = (c & 255u) * (1.0f / 255.0f);
}

static gl_vec3_t mat4_xform_point(const gl_mat4_t *m, gl_vec3_t p)
{
    return gl_vec3(
        m->m[0]*p.x + m->m[4]*p.y + m->m[8]*p.z  + m->m[12],
        m->m[1]*p.x + m->m[5]*p.y + m->m[9]*p.z  + m->m[13],
        m->m[2]*p.x + m->m[6]*p.y + m->m[10]*p.z + m->m[14]);
}

static gl_vec3_t mat4_xform_dir(const gl_mat4_t *m, gl_vec3_t v)
{
    return gl_vec3_norm(gl_vec3(
        m->m[0]*v.x + m->m[4]*v.y + m->m[8]*v.z,
        m->m[1]*v.x + m->m[5]*v.y + m->m[9]*v.z,
        m->m[2]*v.x + m->m[6]*v.y + m->m[10]*v.z));
}

/* Hardware 3D skybox backdrop rendered directly on GPU (zero CPU pixel upload). */
static void draw_hw_skybox(const scene_uniforms_t *u,
                           gl_vec3_t cam_right, gl_vec3_t cam_up, gl_vec3_t cam_fwd,
                           GLfloat tan_half, GLfloat aspect)
{
    enum { GX = 16, GY = 12 };
    GLfloat r[GY + 1][GX + 1], g[GY + 1][GX + 1], b[GY + 1][GX + 1];
    GLfloat sx = tan_half * aspect, sy = tan_half;
    for (int j = 0; j <= GY; j++) {
        GLfloat ny = 1.0f - 2.0f * (GLfloat)j / (GLfloat)GY;
        for (int i = 0; i <= GX; i++) {
            GLfloat nx = -1.0f + 2.0f * (GLfloat)i / (GLfloat)GX;
            gl_vec3_t d = gl_vec3_add(
                gl_vec3_add(cam_fwd, gl_vec3_scale(cam_right, nx * sx)),
                gl_vec3_scale(cam_up, ny * sy));
            unpack_rgb(sample_skybox(d, u), &r[j][i], &g[j][i], &b[j][i]);
        }
    }
    glDisable(GL_DEPTH_TEST);
    glDepthMask(GL_FALSE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glDisable(GL_BLEND);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    glBegin(GL_TRIANGLES);
    for (int j = 0; j < GY; j++) {
        GLfloat y0 = 1.0f - 2.0f * (GLfloat)j / (GLfloat)GY;
        GLfloat y1 = 1.0f - 2.0f * (GLfloat)(j + 1) / (GLfloat)GY;
        for (int i = 0; i < GX; i++) {
            GLfloat x0 = -1.0f + 2.0f * (GLfloat)i / (GLfloat)GX;
            GLfloat x1 = -1.0f + 2.0f * (GLfloat)(i + 1) / (GLfloat)GX;
            glColor4f(r[j][i],     g[j][i],     b[j][i],     1.0f); glVertex3f(x0, y0, 0.999f);
            glColor4f(r[j+1][i],   g[j+1][i],   b[j+1][i],   1.0f); glVertex3f(x0, y1, 0.999f);
            glColor4f(r[j+1][i+1], g[j+1][i+1], b[j+1][i+1], 1.0f); glVertex3f(x1, y1, 0.999f);
            glColor4f(r[j][i],     g[j][i],     b[j][i],     1.0f); glVertex3f(x0, y0, 0.999f);
            glColor4f(r[j+1][i+1], g[j+1][i+1], b[j+1][i+1], 1.0f); glVertex3f(x1, y1, 0.999f);
            glColor4f(r[j][i+1],   g[j][i+1],   b[j][i+1],   1.0f); glVertex3f(x1, y0, 0.999f);
        }
    }
    glEnd();
    glDepthMask(GL_TRUE);
}

/* Hardware 3D reflective checkerboard floor with soft contact shadow & distance fog. */
static void draw_hw_floor(const scene_uniforms_t *u, const gl_mat4_t *vp)
{
    GLfloat dark_r = (u->sky_theme == 2) ? 0.14f : 0.17f;
    GLfloat dark_g = (u->sky_theme == 2) ? 0.09f : 0.21f;
    GLfloat dark_b = (u->sky_theme == 2) ? 0.26f : 0.28f;
    GLfloat lite_r = (u->sky_theme == 2) ? 0.42f : 0.80f;
    GLfloat lite_g = (u->sky_theme == 2) ? 0.20f : 0.85f;
    GLfloat lite_b = (u->sky_theme == 2) ? 0.64f : 0.91f;
    GLfloat floor_y = -1.35f;

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_CULL_FACE);
    glDisable(GL_LIGHTING);
    glEnable(GL_BLEND);
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(vp->m);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();

    enum { TILES = 12 };
    GLfloat tile = 0.80f;
    GLfloat half = (GLfloat)TILES * 0.5f * tile;
    glBegin(GL_TRIANGLES);
    for (int iz = 0; iz < TILES; iz++) {
        GLfloat z0 = -half + (GLfloat)iz * tile;
        GLfloat z1 = z0 + tile;
        for (int ix = 0; ix < TILES; ix++) {
            GLfloat x0 = -half + (GLfloat)ix * tile;
            GLfloat x1 = x0 + tile;
            bool dark = ((ix + iz) & 1) != 0;
            GLfloat br = dark ? dark_r : lite_r;
            GLfloat bg = dark ? dark_g : lite_g;
            GLfloat bb = dark ? dark_b : lite_b;
            GLfloat vx[4] = {x0, x1, x1, x0};
            GLfloat vz[4] = {z1, z1, z0, z0};
            GLfloat cr[4], cg[4], cb[4], ca[4];
            for (int k = 0; k < 4; k++) {
                GLfloat wx = vx[k], wz = vz[k];
                GLfloat dist2 = wx * wx + wz * wz;
                GLfloat sh = 1.0f;
                if (u->shadows) {
                    GLfloat sx = wx + u->light_dir.x * 0.65f;
                    GLfloat sz = wz + u->light_dir.z * 0.65f;
                    GLfloat sd2 = sx * sx + sz * sz;
                    if (sd2 < 2.25f)
                        sh = 0.34f + 0.66f * clamp01((sd2 - 0.55f) * 0.58f);
                }
                GLfloat lit = 0.34f + 0.66f * sh;
                GLfloat rr = br * lit, gg = bg * lit, bb2 = bb * lit;
                if (u->reflections) {
                    gl_vec3_t vd = gl_vec3_norm(gl_vec3(wx - u->eye.x, floor_y - u->eye.y, wz - u->eye.z));
                    GLfloat ry = -vd.y;
                    GLfloat rdotl = vd.x * u->light_dir.x + ry * u->light_dir.y + vd.z * u->light_dir.z;
                    GLfloat er, eg, eb;
                    sample_sky_env(ry, rdotl, u->sky_theme, &er, &eg, &eb);
                    GLfloat om = 1.0f - clamp01(ry);
                    GLfloat fres = 0.16f + 0.38f * om * om;
                    if (fres > 0.52f) fres = 0.52f;
                    GLfloat fsh = fres * (0.45f + 0.55f * sh);
                    rr = rr * (1.0f - fres) + er * fsh;
                    gg = gg * (1.0f - fres) + eg * fsh;
                    bb2 = bb2 * (1.0f - fres) + eb * fsh;
                }
                cr[k] = clamp01(rr);
                cg[k] = clamp01(gg);
                cb[k] = clamp01(bb2);
                ca[k] = (dist2 <= 11.0f) ? 1.0f : clamp01(1.0f - (dist2 - 11.0f) * 0.085f);
            }
            static const int idx[6] = {0, 1, 2, 0, 2, 3};
            for (int k = 0; k < 6; k++) {
                int j = idx[k];
                glColor4f(cr[j], cg[j], cb[j], ca[j]);
                glVertex3f(vx[j], floor_y, vz[j]);
            }
        }
    }
    glEnd();
    glDisable(GL_BLEND);
}

static void shade_hw_cube_point(const scene_uniforms_t *u, gl_vec3_t wp, gl_vec3_t wn,
                                GLfloat br, GLfloat bg, GLfloat bb, bool border,
                                GLfloat *or_, GLfloat *og, GLfloat *ob)
{
    gl_vec3_t v = gl_vec3_norm(gl_vec3_sub(u->eye, wp));
    gl_vec3_t l = u->light_dir;
    if (border) {
        br = br * 0.45f + 0.45f;
        bg = bg * 0.45f + 0.48f;
        bb = bb * 0.45f + 0.54f;
    }
    GLfloat ndotl = gl_vec3_dot(wn, l);
    if (ndotl < 0.0f) ndotl = 0.0f;
    GLfloat ndotv = gl_vec3_dot(wn, v);
    if (ndotv < 0.0f) ndotv = 0.0f;
    GLfloat rx = 2.0f * ndotv * wn.x - v.x;
    GLfloat ry = 2.0f * ndotv * wn.y - v.y;
    GLfloat rz = 2.0f * ndotv * wn.z - v.z;
    GLfloat rdotl = rx * l.x + ry * l.y + rz * l.z;
    GLfloat spec = 0.0f;
    if (rdotl > 0.0f) {
        GLfloat s2 = rdotl * rdotl;
        GLfloat s4 = s2 * s2;
        spec = s4 * s4 * 0.85f;
    }
    GLfloat diff = 0.28f + 0.72f * ndotl;
    GLfloat r = br * diff + spec;
    GLfloat g = bg * diff + spec;
    GLfloat b = bb * diff + spec;
    if (u->reflections) {
        GLfloat er, eg, eb;
        sample_sky_env(ry, rdotl, u->sky_theme, &er, &eg, &eb);
        GLfloat omv = 1.0f - ndotv;
        GLfloat fres = 0.22f + 0.46f * omv * omv + (border ? 0.14f : 0.0f);
        if (fres > 0.76f) fres = 0.76f;
        r = r * (1.0f - fres) + er * fres;
        g = g * (1.0f - fres) + eg * fres;
        b = b * (1.0f - fres) + eb * fres;
    }
    *or_ = clamp01(r);
    *og  = clamp01(g);
    *ob  = clamp01(b);
}

/* Hardware 3D beveled glossy cube (6 faces x 6x6 bevel+panel grid, Phong+Fresnel+Specular). */
static void draw_hw_cube(const scene_uniforms_t *u, const gl_mat4_t *model, GLfloat alpha)
{
    static const GLfloat knots[7] = {0.0f, 0.08f, 0.29f, 0.50f, 0.71f, 0.92f, 1.0f};
    glDisable(GL_LIGHTING);
    glBegin(GL_TRIANGLES);
    for (int f = 0; f < 6; f++) {
        const gl_vertex_t *q = &cube_verts[f * 4];
        gl_vec3_t p00 = q[0].pos;
        gl_vec3_t du  = gl_vec3_sub(q[1].pos, q[0].pos);
        gl_vec3_t dv  = gl_vec3_sub(q[3].pos, q[0].pos);
        gl_vec3_t wn  = mat4_xform_dir(model, q[0].normal);
        GLfloat c0r, c0g, c0b, c1r, c1g, c1b;
        unpack_rgb(q[0].color, &c0r, &c0g, &c0b);
        unpack_rgb(q[3].color, &c1r, &c1g, &c1b);

        for (int j = 0; j < 6; j++) {
            GLfloat v0 = knots[j], v1 = knots[j + 1];
            for (int i = 0; i < 6; i++) {
                GLfloat u0 = knots[i], u1 = knots[i + 1];
                bool border = (i == 0 || i == 5 || j == 0 || j == 5);
                bool checker = (!border && (((i - 1) + (j - 1)) & 1) != 0);
                GLfloat scale = checker ? 0.91f : 1.0f;
                GLfloat us[4] = {u0, u1, u1, u0};
                GLfloat vs[4] = {v0, v0, v1, v1};
                gl_vec3_t lp[4];
                GLfloat cr[4], cg[4], cb[4];
                for (int k = 0; k < 4; k++) {
                    lp[k] = gl_vec3_add(p00, gl_vec3_add(gl_vec3_scale(du, us[k]),
                                                         gl_vec3_scale(dv, vs[k])));
                    gl_vec3_t wp = mat4_xform_point(model, lp[k]);
                    GLfloat br = (c0r * (1.0f - vs[k]) + c1r * vs[k]) * scale;
                    GLfloat bg = (c0g * (1.0f - vs[k]) + c1g * vs[k]) * scale;
                    GLfloat bb = (c0b * (1.0f - vs[k]) + c1b * vs[k]) * scale;
                    shade_hw_cube_point(u, wp, wn, br, bg, bb, border, &cr[k], &cg[k], &cb[k]);
                }
                static const int idx[6] = {0, 1, 2, 0, 2, 3};
                for (int k = 0; k < 6; k++) {
                    int m = idx[k];
                    glColor4f(cr[m], cg[m], cb[m], alpha);
                    glVertex3f(lp[m].x, lp[m].y, lp[m].z);
                }
            }
        }
    }
    glEnd();
}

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
    unsigned max_w = low_mem ? 160u : 200u;
    unsigned max_h = low_mem ? 120u : 150u;
    unsigned rw = w, rh = h;
    glFitResolution(w, h, max_w, max_h, &rw, &rh);
    gl_context_t *ctx = glCreateContext(rw, rh, GL_CTX_DEPTH | GL_CTX_SHADOW_128);
    if (!ctx) {
        ciel_gui_close(win);
        return 1;
    }
    if (glIsHardwareAccelerated(ctx) && !low_mem) {
        max_w = 480u;
        max_h = 360u;
        glFitResolution(w, h, max_w, max_h, &rw, &rh);
        glResizeContext(ctx, rw, rh);
    }
    ciel_gui_timer(win, 16);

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
                unsigned mw = hires ? (low_mem ? 240u : 320u) : max_w;
                unsigned mh = hires ? (low_mem ? 180u : 240u) : max_h;
                glFitResolution(w, h, mw, mh, &rw, &rh);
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
                unsigned mw = hires ? (low_mem ? 240u : 320u) : max_w;
                unsigned mh = hires ? (low_mem ? 180u : 240u) : max_h;
                glFitResolution(w, h, mw, mh, &rw, &rh);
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

            bool hw3d = glIsHardwareAccelerated(ctx);

            /* 1. Shadow Map Depth Pass from light point of view (CPU software path) */
            if (shadows && !hw3d) {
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
            GLfloat aspect = (GLfloat)w / (GLfloat)h;
            if (hw3d) {
                draw_hw_skybox(&uni, cam_right, cam_up, cam_fwd, tan_half, aspect);
            } else {
                glDrawSkybox(sample_skybox, &uni, cam_right, cam_up, cam_fwd, tan_half);
            }

            glEnable(GL_DEPTH_TEST);
            glEnable(GL_CULL_FACE);
            if (wireframe) glEnable(GL_WIREFRAME); else glDisable(GL_WIREFRAME);

            glMatrixMode(GL_PROJECTION);
            glLoadIdentity();
            glPerspective(fovy, aspect, 0.2f, 40.0f);
            gl_mat4_t view = gl_mat4_lookat(eye, target, gl_vec3(0.0f, 1.0f, 0.0f));
            gl_mat4_t proj;
            glGetMatrixf(GL_PROJECTION, proj.m);
            gl_mat4_t vp = gl_mat4_mul(proj, view);
            glLoadMatrixf(vp.m);

            /* 3. Reflective Checkerboard Floor (GPU 3D mesh when HW accelerated, ray-plane on CPU) */
            if (wireframe) {
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glDisable(GL_BLEND);
                glUseFragmentShader(NULL, NULL);
                glDrawMesh(floor_verts, 4, floor_indices, 6);
            } else if (hw3d) {
                draw_hw_floor(&uni, &vp);
            } else {
                render_floor_fast(ctx, &uni, cam_right, cam_up, cam_fwd,
                                  tan_half, aspect);
            }

            /* 4. Planar Mirror Reflection of the Cube on the Glossy Floor */
            if (reflections && !wireframe) {
                uni.is_mirror_pass = true;
                glDepthMask(GL_FALSE);
                glDisable(GL_DEPTH_TEST);
                glEnable(GL_CULL_FACE);
                glCullFace(GL_FRONT); /* mirrored winding flips front/back */
                glEnable(GL_BLEND);
                glMatrixMode(GL_PROJECTION);
                glLoadMatrixf(vp.m);
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glTranslatef(0.0f, -2.70f - (0.15f + bob), 0.0f);
                glScalef(1.0f, -1.0f, 1.0f);
                glRotatef(rot_y, 0.0f, 1.0f, 0.0f);
                glRotatef(rot_x, 1.0f, 0.0f, 0.0f);
                if (hw3d) {
                    gl_mat4_t mv;
                    glGetMatrixf(GL_MODELVIEW, mv.m);
                    glUseFragmentShader(NULL, NULL);
                    draw_hw_cube(&uni, &mv, 0.34f);
                } else {
                    glUseFragmentShader(cube_frag_shader, &uni);
                    glDrawMesh(cube_verts, 24, cube_indices, 36);
                }
                uni.is_mirror_pass = false;
            }

            /* 5. Main Rotating 3D Cube (GPU 3D beveled glossy mesh when HW, Phong shader on CPU) */
            glEnable(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            glDisable(GL_BLEND);
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            glMatrixMode(GL_PROJECTION);
            glLoadMatrixf(vp.m);
            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            glTranslatef(0.0f, 0.15f + bob, 0.0f);
            glRotatef(rot_y, 0.0f, 1.0f, 0.0f);
            glRotatef(rot_x, 1.0f, 0.0f, 0.0f);
            if (hw3d) {
                gl_mat4_t mv;
                glGetMatrixf(GL_MODELVIEW, mv.m);
                glUseFragmentShader(NULL, NULL);
                draw_hw_cube(&uni, &mv, 1.0f);
            } else {
                glUseFragmentShader(cube_frag_shader, &uni);
                glDrawMesh(cube_verts, 24, cube_indices, 36);
            }
            glUseFragmentShader(NULL, NULL);

            /* HUD */
            frames++;
            if (now - fps_tick >= 500) {
                fps = (frames * 1000u) / (now - fps_tick);
                frames = 0;
                fps_tick = now;
            }
            static const char *const sky_names[3] = {"Day", "Sunset", "Synth"};
            char hud[96];
            snprintf(hud, sizeof(hud), "%uFPS %s S:%s R:%s [%s]",
                     fps, sky_names[sky_theme],
                     shadows ? "ON" : "OFF", reflections ? "ON" : "OFF",
                     hw3d ? glGetRendererString(ctx) : "SW");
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
