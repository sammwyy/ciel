#include "internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static inline uint32_t f32_bits(GLfloat f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static inline GLfloat clamp01(GLfloat v)
{
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

static inline gl_vec4_t unpack_color(uint32_t c)
{
    return (gl_vec4_t){
        ((c >> 16) & 255u) * (1.0f / 255.0f),
        ((c >> 8)  & 255u) * (1.0f / 255.0f),
        (c & 255u) * (1.0f / 255.0f),
        ((c >> 24) & 255u) * (1.0f / 255.0f)
    };
}

static gl_xvert_t xform_vert(const gl_vertex_t *v, const gl_mat4_t *mv, const gl_mat4_t *mvp)
{
    gl_xvert_t o;
    gl_vec4_t p = {v->pos.x, v->pos.y, v->pos.z, 1.0f};
    o.clip = gl_mat4_mul_vec4(*mvp, p);
    gl_vec4_t w = gl_mat4_mul_vec4(*mv, p);
    o.world = gl_vec3(w.x, w.y, w.z);
    /* Upper 3x3 rotation/scale for normal */
    o.normal = gl_vec3_norm(gl_vec3(
        mv->m[0] * v->normal.x + mv->m[4] * v->normal.y + mv->m[8]  * v->normal.z,
        mv->m[1] * v->normal.x + mv->m[5] * v->normal.y + mv->m[9]  * v->normal.z,
        mv->m[2] * v->normal.x + mv->m[6] * v->normal.y + mv->m[10] * v->normal.z));
    o.uv = v->uv;
    o.color = unpack_color(v->color);
    return o;
}

static gl_xvert_t lerp_xvert(const gl_xvert_t *a, const gl_xvert_t *b, GLfloat t)
{
    gl_xvert_t r;
    r.clip   = (gl_vec4_t){a->clip.x + (b->clip.x - a->clip.x) * t,
                           a->clip.y + (b->clip.y - a->clip.y) * t,
                           a->clip.z + (b->clip.z - a->clip.z) * t,
                           a->clip.w + (b->clip.w - a->clip.w) * t};
    r.world  = gl_vec3(a->world.x + (b->world.x - a->world.x) * t,
                       a->world.y + (b->world.y - a->world.y) * t,
                       a->world.z + (b->world.z - a->world.z) * t);
    r.normal = gl_vec3(a->normal.x + (b->normal.x - a->normal.x) * t,
                       a->normal.y + (b->normal.y - a->normal.y) * t,
                       a->normal.z + (b->normal.z - a->normal.z) * t);
    r.uv     = (gl_vec2_t){a->uv.x + (b->uv.x - a->uv.x) * t,
                           a->uv.y + (b->uv.y - a->uv.y) * t};
    r.color  = (gl_vec4_t){a->color.x + (b->color.x - a->color.x) * t,
                           a->color.y + (b->color.y - a->color.y) * t,
                           a->color.z + (b->color.z - a->color.z) * t,
                           a->color.w + (b->color.w - a->color.w) * t};
    return r;
}

/* Clip triangle against near plane (clip.z + clip.w >= 0, clip.w > 1e-4) */
static int clip_near(const gl_xvert_t in[3], gl_xvert_t out[4])
{
    int count = 0;
    for (int i = 0; i < 3; i++) {
        const gl_xvert_t *a = &in[i];
        const gl_xvert_t *b = &in[(i + 1) % 3];
        GLfloat da = a->clip.z + a->clip.w;
        GLfloat db = b->clip.z + b->clip.w;
        bool ina = (da >= 0.0f && a->clip.w > 1e-4f);
        bool inb = (db >= 0.0f && b->clip.w > 1e-4f);
        if (ina)
            out[count++] = *a;
        if (ina != inb) {
            GLfloat denom = da - db;
            GLfloat t = (denom != 0.0f) ? (da / denom) : 0.5f;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            out[count++] = lerp_xvert(a, b, t);
        }
    }
    return count;
}

static inline int fast_floor_i(GLfloat x)
{
    int i = (int)x;
    return (x < (GLfloat)i) ? (i - 1) : i;
}

static inline int fast_ceil_i(GLfloat x)
{
    int i = (int)x;
    return (x > (GLfloat)i) ? (i + 1) : i;
}

static inline int clamp255_fp16(int32_t v)
{
    if (v <= 0) return 0;
    int32_t i = v >> 16;
    return i >= 255 ? 255 : (int)i;
}

static inline GLfloat edge_fn(GLfloat ax, GLfloat ay, GLfloat bx, GLfloat by, GLfloat px, GLfloat py)
{
    return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
}

static void raster_triangle(gl_context_t *ctx, const gl_xvert_t *v0,
                            const gl_xvert_t *v1, const gl_xvert_t *v2)
{
    int tw = ctx->shadow_pass ? (int)ctx->shadow_size : ctx->vp_w;
    int th = ctx->shadow_pass ? (int)ctx->shadow_size : ctx->vp_h;
    int ox = ctx->shadow_pass ? 0 : ctx->vp_x;
    int oy = ctx->shadow_pass ? 0 : ctx->vp_y;
    int bw = ctx->shadow_pass ? (int)ctx->shadow_size : (int)ctx->width;
    int bh = ctx->shadow_pass ? (int)ctx->shadow_size : (int)ctx->height;

    GLfloat iw0 = 1.0f / v0->clip.w;
    GLfloat iw1 = 1.0f / v1->clip.w;
    GLfloat iw2 = 1.0f / v2->clip.w;

    GLfloat x0 = ox + (v0->clip.x * iw0 * 0.5f + 0.5f) * (GLfloat)tw;
    GLfloat y0 = oy + (0.5f - v0->clip.y * iw0 * 0.5f) * (GLfloat)th;
    GLfloat z0 = v0->clip.z * iw0 * 0.5f + 0.5f;

    GLfloat x1 = ox + (v1->clip.x * iw1 * 0.5f + 0.5f) * (GLfloat)tw;
    GLfloat y1 = oy + (0.5f - v1->clip.y * iw1 * 0.5f) * (GLfloat)th;
    GLfloat z1 = v1->clip.z * iw1 * 0.5f + 0.5f;

    GLfloat x2 = ox + (v2->clip.x * iw2 * 0.5f + 0.5f) * (GLfloat)tw;
    GLfloat y2 = oy + (0.5f - v2->clip.y * iw2 * 0.5f) * (GLfloat)th;
    GLfloat z2 = v2->clip.z * iw2 * 0.5f + 0.5f;

    /* edge_fn(a,b,p) = (p-a)x(b-a); with screen y-down, CCW clip triangles have area > 0 */
    GLfloat area = edge_fn(x0, y0, x1, y1, x2, y2);
    if (area > -1e-4f && area < 1e-4f)
        return;

    bool is_ccw = (area > 0.0f);
    if (ctx->cull_face) {
        bool is_front = (ctx->front_face == GL_CCW) ? is_ccw : !is_ccw;
        if ((ctx->cull_mode == GL_BACK && !is_front) ||
            (ctx->cull_mode == GL_FRONT && is_front))
            return;
    }

    ctx->frame_triangles++;

    /* Wireframe mode */
    if (!ctx->shadow_pass && ctx->wireframe) {
        uint32_t col = gl_pack_rgba(v0->color.x, v0->color.y, v0->color.z, 1.0f);
        glDrawLine2D((int)x0, (int)y0, (int)x1, (int)y1, col);
        glDrawLine2D((int)x1, (int)y1, (int)x2, (int)y2, col);
        glDrawLine2D((int)x2, (int)y2, (int)x0, (int)y0, col);
        return;
    }

    /* Ensure positive area for unified inside test */
    if (area < 0.0f) {
        const gl_xvert_t *tv = v1; v1 = v2; v2 = tv;
        GLfloat t;
        t = x1; x1 = x2; x2 = t;
        t = y1; y1 = y2; y2 = t;
        t = z1; z1 = z2; z2 = t;
        t = iw1; iw1 = iw2; iw2 = t;
        area = -area;
    }
    GLfloat inv_area = 1.0f / area;

    /* Clamped bounding box */
    GLfloat fminx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2);
    GLfloat fmaxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
    GLfloat fminy = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    GLfloat fmaxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);

    int minx = fast_floor_i(fminx);
    int maxx = fast_ceil_i(fmaxx);
    int miny = fast_floor_i(fminy);
    int maxy = fast_ceil_i(fmaxy);
    int clx0 = ox < 0 ? 0 : ox;
    int cly0 = oy < 0 ? 0 : oy;
    int clx1 = (ox + tw > bw) ? bw - 1 : ox + tw - 1;
    int cly1 = (oy + th > bh) ? bh - 1 : oy + th - 1;
    if (minx < clx0) minx = clx0;
    if (miny < cly0) miny = cly0;
    if (maxx > clx1) maxx = clx1;
    if (maxy > cly1) maxy = cly1;
    if (minx > maxx || miny > maxy)
        return;

    /* Edge step deltas */
    GLfloat dx12 = y2 - y1, dy12 = x1 - x2;
    GLfloat dx20 = y0 - y2, dy20 = x2 - x0;
    GLfloat dx01 = y1 - y0, dy01 = x0 - x1;

    GLfloat px0 = (GLfloat)minx + 0.5f;
    GLfloat py0 = (GLfloat)miny + 0.5f;
    GLfloat w0_row = edge_fn(x1, y1, x2, y2, px0, py0);
    GLfloat w1_row = edge_fn(x2, y2, x0, y0, px0, py0);
    GLfloat w2_row = edge_fn(x0, y0, x1, y1, px0, py0);

    GLfloat db0_dx = dx12 * inv_area, db1_dx = dx20 * inv_area;
    GLfloat db0_dy = dy12 * inv_area, db1_dy = dy20 * inv_area;
    GLfloat dz_dx = (z0 - z2) * db0_dx + (z1 - z2) * db1_dx;
    GLfloat dz_dy = (z0 - z2) * db0_dy + (z1 - z2) * db1_dy;

    /* Fast path 1: shadow depth-only pass */
    if (ctx->shadow_pass) {
        uint16_t *sd = ctx->shadow_depth;
        GLfloat b0_r = w0_row * inv_area, b1_r = w1_row * inv_area;
        GLfloat z_row = z2 + (z0 - z2) * b0_r + (z1 - z2) * b1_r;
        for (int y = miny; y <= maxy; y++) {
            GLfloat e0 = w0_row, e1 = w1_row, e2 = w2_row, z = z_row;
            uint16_t *drow = sd + y * bw;
            bool entered = false;
            for (int x = minx; x <= maxx; x++) {
                if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) {
                    entered = true;
                    if (z >= 0.0f && z <= 1.0f) {
                        uint16_t dz = (uint16_t)(z * 65535.0f);
                        if (dz < drow[x])
                            drow[x] = dz;
                    }
                } else if (entered) {
                    break;
                }
                e0 += dx12; e1 += dx20; e2 += dx01; z += dz_dx;
            }
            w0_row += dy12; w1_row += dy20; w2_row += dy01; z_row += dz_dy;
        }
        return;
    }

    bool use_depth = ctx->depth_test && ctx->depth != NULL;
    bool write_depth = ctx->depth_write && ctx->depth != NULL;
    bool use_blend = ctx->blend;
    gl_frag_shader_t fsh = ctx->frag_shader;

    /* Fast path 2: fixed-point Gouraud color triangle (no shader, no texture) */
    if (!fsh && !(ctx->texture_2d && ctx->bound_tex)) {
        GLfloat r0 = v0->color.x, g0 = v0->color.y, bl0 = v0->color.z, a0 = v0->color.w;
        GLfloat r1 = v1->color.x, g1 = v1->color.y, bl1 = v1->color.z, a1 = v1->color.w;
        GLfloat r2 = v2->color.x, g2 = v2->color.y, bl2 = v2->color.z, a2 = v2->color.w;
        if (ctx->lighting) {
            GLfloat d0 = gl_vec3_dot(v0->normal, ctx->light_dir);
            GLfloat d1 = gl_vec3_dot(v1->normal, ctx->light_dir);
            GLfloat d2 = gl_vec3_dot(v2->normal, ctx->light_dir);
            GLfloat l0 = (d0 > 0.0f ? d0 : 0.0f) * 0.78f + ctx->ambient.x;
            GLfloat l1 = (d1 > 0.0f ? d1 : 0.0f) * 0.78f + ctx->ambient.x;
            GLfloat l2 = (d2 > 0.0f ? d2 : 0.0f) * 0.78f + ctx->ambient.x;
            if (l0 > 1.0f) l0 = 1.0f;
            if (l1 > 1.0f) l1 = 1.0f;
            if (l2 > 1.0f) l2 = 1.0f;
            r0 *= l0; g0 *= l0; bl0 *= l0;
            r1 *= l1; g1 *= l1; bl1 *= l1;
            r2 *= l2; g2 *= l2; bl2 *= l2;
        }
        const GLfloat s255 = 255.0f * 65536.0f;
        GLfloat b0_r = w0_row * inv_area, b1_r = w1_row * inv_area;
        int32_t dr_x = (int32_t)(((r0 - r2) * db0_dx + (r1 - r2) * db1_dx) * s255);
        int32_t dg_x = (int32_t)(((g0 - g2) * db0_dx + (g1 - g2) * db1_dx) * s255);
        int32_t db_x = (int32_t)(((bl0 - bl2) * db0_dx + (bl1 - bl2) * db1_dx) * s255);
        int32_t dr_y = (int32_t)(((r0 - r2) * db0_dy + (r1 - r2) * db1_dy) * s255);
        int32_t dg_y = (int32_t)(((g0 - g2) * db0_dy + (g1 - g2) * db1_dy) * s255);
        int32_t db_y = (int32_t)(((bl0 - bl2) * db0_dy + (bl1 - bl2) * db1_dy) * s255);
        int32_t r_row = (int32_t)((r2 + (r0 - r2) * b0_r + (r1 - r2) * b1_r) * s255);
        int32_t g_row = (int32_t)((g2 + (g0 - g2) * b0_r + (g1 - g2) * b1_r) * s255);
        int32_t b_row = (int32_t)((bl2 + (bl0 - bl2) * b0_r + (bl1 - bl2) * b1_r) * s255);
        int32_t da_x = use_blend ? (int32_t)(((a0 - a2) * db0_dx + (a1 - a2) * db1_dx) * s255) : 0;
        int32_t da_y = use_blend ? (int32_t)(((a0 - a2) * db0_dy + (a1 - a2) * db1_dy) * s255) : 0;
        int32_t a_row = use_blend ? (int32_t)((a2 + (a0 - a2) * b0_r + (a1 - a2) * b1_r) * s255) : 0;
        GLfloat z_row = z2 + (z0 - z2) * b0_r + (z1 - z2) * b1_r;

        for (int y = miny; y <= maxy; y++) {
            GLfloat e0 = w0_row, e1 = w1_row, e2 = w2_row, z = z_row;
            int32_t cr = r_row, cg = g_row, cb = b_row, ca = a_row;
            uint32_t *crow = ctx->color + y * bw;
            uint16_t *drow = ctx->depth ? ctx->depth + y * bw : NULL;
            bool entered = false;
            for (int x = minx; x <= maxx; x++) {
                if (e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) {
                    entered = true;
                    uint16_t dz = (z <= 0.0f) ? 0u : (z >= 1.0f ? 65535u : (uint16_t)(z * 65535.0f));
                    if (!use_depth || dz <= drow[x]) {
                        uint32_t col = ((uint32_t)clamp255_fp16(cr) << 16) |
                                       ((uint32_t)clamp255_fp16(cg) << 8)  |
                                       (uint32_t)clamp255_fp16(cb);
                        if (use_blend) {
                            col |= ((uint32_t)clamp255_fp16(ca) << 24);
                            crow[x] = gl_blend_argb(crow[x], col);
                        } else {
                            crow[x] = col | 0xFF000000u;
                        }
                        if (write_depth && drow)
                            drow[x] = dz;
                    }
                } else if (entered) {
                    break;
                }
                e0 += dx12; e1 += dx20; e2 += dx01;
                cr += dr_x; cg += dg_x; cb += db_x; ca += da_x;
                z += dz_dx;
            }
            w0_row += dy12; w1_row += dy20; w2_row += dy01;
            r_row += dr_y; g_row += dg_y; b_row += db_y; a_row += da_y;
            z_row += dz_dy;
        }
        return;
    }

    /* Full perspective-correct path with incremental attribute stepping & scanline early-exit */
    gl_vec4_t c0 = {v0->color.x * iw0, v0->color.y * iw0, v0->color.z * iw0, v0->color.w * iw0};
    gl_vec4_t c1 = {v1->color.x * iw1, v1->color.y * iw1, v1->color.z * iw1, v1->color.w * iw1};
    gl_vec4_t c2 = {v2->color.x * iw2, v2->color.y * iw2, v2->color.z * iw2, v2->color.w * iw2};
    gl_vec3_t wp0 = gl_vec3_scale(v0->world, iw0);
    gl_vec3_t wp1 = gl_vec3_scale(v1->world, iw1);
    gl_vec3_t wp2 = gl_vec3_scale(v2->world, iw2);
    gl_vec3_t n0  = gl_vec3_scale(v0->normal, iw0);
    gl_vec3_t n1  = gl_vec3_scale(v1->normal, iw1);
    gl_vec3_t n2  = gl_vec3_scale(v2->normal, iw2);
    gl_vec2_t uv0 = {v0->uv.x * iw0, v0->uv.y * iw0};
    gl_vec2_t uv1 = {v1->uv.x * iw1, v1->uv.y * iw1};
    gl_vec2_t uv2 = {v2->uv.x * iw2, v2->uv.y * iw2};

    GLfloat b0_r = w0_row * inv_area, b1_r = w1_row * inv_area;
    GLfloat diw_dx = (iw0 - iw2) * db0_dx + (iw1 - iw2) * db1_dx;
    GLfloat diw_dy = (iw0 - iw2) * db0_dy + (iw1 - iw2) * db1_dy;
    GLfloat iw_row = iw2 + (iw0 - iw2) * b0_r + (iw1 - iw2) * b1_r;
    GLfloat z_row  = z2 + (z0 - z2) * b0_r + (z1 - z2) * b1_r;

    gl_vec2_t duv_dx = {(uv0.x - uv2.x) * db0_dx + (uv1.x - uv2.x) * db1_dx,
                        (uv0.y - uv2.y) * db0_dx + (uv1.y - uv2.y) * db1_dx};
    gl_vec2_t duv_dy = {(uv0.x - uv2.x) * db0_dy + (uv1.x - uv2.x) * db1_dy,
                        (uv0.y - uv2.y) * db0_dy + (uv1.y - uv2.y) * db1_dy};
    gl_vec2_t uv_row = {uv2.x + (uv0.x - uv2.x) * b0_r + (uv1.x - uv2.x) * b1_r,
                        uv2.y + (uv0.y - uv2.y) * b0_r + (uv1.y - uv2.y) * b1_r};

    gl_vec3_t dwp_dx = gl_vec3((wp0.x - wp2.x) * db0_dx + (wp1.x - wp2.x) * db1_dx,
                               (wp0.y - wp2.y) * db0_dx + (wp1.y - wp2.y) * db1_dx,
                               (wp0.z - wp2.z) * db0_dx + (wp1.z - wp2.z) * db1_dx);
    gl_vec3_t dwp_dy = gl_vec3((wp0.x - wp2.x) * db0_dy + (wp1.x - wp2.x) * db1_dy,
                               (wp0.y - wp2.y) * db0_dy + (wp1.y - wp2.y) * db1_dy,
                               (wp0.z - wp2.z) * db0_dy + (wp1.z - wp2.z) * db1_dy);
    gl_vec3_t wp_row = gl_vec3(wp2.x + (wp0.x - wp2.x) * b0_r + (wp1.x - wp2.x) * b1_r,
                               wp2.y + (wp0.y - wp2.y) * b0_r + (wp1.y - wp2.y) * b1_r,
                               wp2.z + (wp0.z - wp2.z) * b0_r + (wp1.z - wp2.z) * b1_r);

    gl_vec3_t dn_dx = gl_vec3((n0.x - n2.x) * db0_dx + (n1.x - n2.x) * db1_dx,
                              (n0.y - n2.y) * db0_dx + (n1.y - n2.y) * db1_dx,
                              (n0.z - n2.z) * db0_dx + (n1.z - n2.z) * db1_dx);
    gl_vec3_t dn_dy = gl_vec3((n0.x - n2.x) * db0_dy + (n1.x - n2.x) * db1_dy,
                              (n0.y - n2.y) * db0_dy + (n1.y - n2.y) * db1_dy,
                              (n0.z - n2.z) * db0_dy + (n1.z - n2.z) * db1_dy);
    gl_vec3_t n_row = gl_vec3(n2.x + (n0.x - n2.x) * b0_r + (n1.x - n2.x) * b1_r,
                              n2.y + (n0.y - n2.y) * b0_r + (n1.y - n2.y) * b1_r,
                              n2.z + (n0.z - n2.z) * b0_r + (n1.z - n2.z) * b1_r);

    gl_vec4_t dc_dx = {(c0.x - c2.x) * db0_dx + (c1.x - c2.x) * db1_dx,
                       (c0.y - c2.y) * db0_dx + (c1.y - c2.y) * db1_dx,
                       (c0.z - c2.z) * db0_dx + (c1.z - c2.z) * db1_dx,
                       (c0.w - c2.w) * db0_dx + (c1.w - c2.w) * db1_dx};
    gl_vec4_t dc_dy = {(c0.x - c2.x) * db0_dy + (c1.x - c2.x) * db1_dy,
                       (c0.y - c2.y) * db0_dy + (c1.y - c2.y) * db1_dy,
                       (c0.z - c2.z) * db0_dy + (c1.z - c2.z) * db1_dy,
                       (c0.w - c2.w) * db0_dy + (c1.w - c2.w) * db1_dy};
    gl_vec4_t c_row = {c2.x + (c0.x - c2.x) * b0_r + (c1.x - c2.x) * b1_r,
                       c2.y + (c0.y - c2.y) * b0_r + (c1.y - c2.y) * b1_r,
                       c2.z + (c0.z - c2.z) * b0_r + (c1.z - c2.z) * b1_r,
                       c2.w + (c0.w - c2.w) * b0_r + (c1.w - c2.w) * b1_r};

    for (int y = miny; y <= maxy; y++) {
        GLfloat e0 = w0_row, e1 = w1_row, e2 = w2_row;
        /* Fast scanline entry: step only the 3 edge functions until inside triangle */
        int x = minx;
        while (x <= maxx && (e0 < 0.0f || e1 < 0.0f || e2 < 0.0f)) {
            e0 += dx12; e1 += dx20; e2 += dx01;
            x++;
        }
        if (x <= maxx) {
            GLfloat xoff = (GLfloat)(x - minx);
            GLfloat iw = iw_row + diw_dx * xoff;
            GLfloat z  = z_row  + dz_dx  * xoff;
            gl_vec2_t uv = {uv_row.x + duv_dx.x * xoff, uv_row.y + duv_dx.y * xoff};
            gl_vec3_t wp = {wp_row.x + dwp_dx.x * xoff, wp_row.y + dwp_dx.y * xoff, wp_row.z + dwp_dx.z * xoff};
            gl_vec3_t nn = {n_row.x  + dn_dx.x  * xoff, n_row.y  + dn_dx.y  * xoff, n_row.z  + dn_dx.z  * xoff};
            gl_vec4_t cc = {c_row.x  + dc_dx.x  * xoff, c_row.y  + dc_dx.y  * xoff,
                            c_row.z  + dc_dx.z  * xoff, c_row.w  + dc_dx.w  * xoff};
            uint32_t *crow = ctx->color + y * bw;
            uint16_t *drow = ctx->depth ? ctx->depth + y * bw : NULL;
            for (; x <= maxx && e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f; x++) {
                uint16_t dz = (z <= 0.0f) ? 0u : (z >= 1.0f ? 65535u : (uint16_t)(z * 65535.0f));
                if (!use_depth || dz <= drow[x]) {
                    GLfloat w = 1.0f / iw;
                    uint32_t col;
                    if (fsh) {
                        gl_frag_in_t fin;
                        fin.x = x;
                        fin.y = y;
                        fin.depth = z;
                        fin.world_pos = gl_vec3(wp.x * w, wp.y * w, wp.z * w);
                        fin.normal    = gl_vec3(nn.x * w, nn.y * w, nn.z * w);
                        fin.uv        = (gl_vec2_t){uv.x * w, uv.y * w};
                        fin.color     = (gl_vec4_t){cc.x * w, cc.y * w, cc.z * w, cc.w * w};
                        fin.uniforms  = ctx->frag_uniforms;
                        col = fsh(&fin);
                    } else {
                        col = gl_sample_tex2d(ctx->bound_tex, uv.x * w, uv.y * w);
                    }
                    if (!use_blend || (col >> 24) != 0u) {
                        crow[x] = use_blend ? gl_blend_argb(crow[x], col) : (col | 0xFF000000u);
                        if (write_depth && drow)
                            drow[x] = dz;
                    }
                }
                e0 += dx12; e1 += dx20; e2 += dx01;
                iw += diw_dx; z += dz_dx;
                uv.x += duv_dx.x; uv.y += duv_dx.y;
                if (fsh) {
                    wp.x += dwp_dx.x; wp.y += dwp_dx.y; wp.z += dwp_dx.z;
                    nn.x += dn_dx.x;  nn.y += dn_dx.y;  nn.z += dn_dx.z;
                    cc.x += dc_dx.x;  cc.y += dc_dx.y;  cc.z += dc_dx.z; cc.w += dc_dx.w;
                }
            }
        }
        w0_row += dy12; w1_row += dy20; w2_row += dy01;
        iw_row += diw_dy; z_row += dz_dy;
        uv_row.x += duv_dy.x; uv_row.y += duv_dy.y;
        if (fsh) {
            wp_row.x += dwp_dy.x; wp_row.y += dwp_dy.y; wp_row.z += dwp_dy.z;
            n_row.x  += dn_dy.x;  n_row.y  += dn_dy.y;  n_row.z  += dn_dy.z;
            c_row.x  += dc_dy.x;  c_row.y  += dc_dy.y;  c_row.z  += dc_dy.z; c_row.w += dc_dy.w;
        }
    }
}

static void hw_pack_vert(const gl_context_t *ctx, const gl_xvert_t *v, ciel_gpu3d_vert_t *out)
{
    GLfloat r = v->color.x, g = v->color.y, b = v->color.z, a = v->color.w;
    if (ctx->lighting) {
        GLfloat d = gl_vec3_dot(v->normal, ctx->light_dir);
        GLfloat l = (d > 0.0f ? d : 0.0f) * 0.78f + ctx->ambient.x;
        if (l > 1.0f) l = 1.0f;
        r *= l; g *= l; b *= l;
    }
    r = clamp01(r); g = clamp01(g); b = clamp01(b); a = clamp01(a);
    GLfloat iw = 1.0f / v->clip.w;
    GLfloat sx = (v->clip.x * iw * 0.5f + 0.5f) * (GLfloat)ctx->width;
    GLfloat sy = (0.5f - v->clip.y * iw * 0.5f) * (GLfloat)ctx->height;
    GLfloat sz = clamp01(v->clip.z * iw * 0.5f + 0.5f);
    out->x = f32_bits(v->clip.x);
    out->y = f32_bits(v->clip.y);
    out->z = f32_bits(v->clip.z);
    out->w = f32_bits(v->clip.w);
    out->r = f32_bits(r);
    out->g = f32_bits(g);
    out->b = f32_bits(b);
    out->a = f32_bits(a);
    out->sx = f32_bits(sx);
    out->sy = f32_bits(sy);
    out->sz = f32_bits(sz);
    out->rhw = f32_bits(iw);
    out->color = gl_pack_rgba(r, g, b, a);
    out->_pad[0] = out->_pad[1] = out->_pad[2] = 0;
}

static bool hw_queue_triangle(gl_context_t *ctx, const gl_xvert_t *v0,
                              const gl_xvert_t *v1, const gl_xvert_t *v2)
{
    if (!gl_hw_can_raster(ctx))
        return false;
    uint32_t flags = gl_hw_current_flags(ctx);
    if ((ctx->hw_count && ctx->hw_state_flags != flags) ||
        ctx->hw_count + 3u > GL_HW_BATCH_MAX)
        gl_hw_flush_ex(ctx, false);
    if (!ctx->hw_accel)
        return false;
    ctx->hw_state_flags = flags;
    hw_pack_vert(ctx, v0, &ctx->hw_verts[ctx->hw_count++]);
    hw_pack_vert(ctx, v1, &ctx->hw_verts[ctx->hw_count++]);
    hw_pack_vert(ctx, v2, &ctx->hw_verts[ctx->hw_count++]);
    ctx->frame_triangles++;
    return true;
}

void gl_submit_triangle(gl_context_t *ctx, const gl_vertex_t *a,
                        const gl_vertex_t *b, const gl_vertex_t *c,
                        const gl_mat4_t *mv, const gl_mat4_t *mvp)
{
    gl_xvert_t tri[3] = {
        xform_vert(a, mv, mvp),
        xform_vert(b, mv, mvp),
        xform_vert(c, mv, mvp)
    };
    /* Trivial reject outside frustum */
    if ((tri[0].clip.x < -tri[0].clip.w && tri[1].clip.x < -tri[1].clip.w && tri[2].clip.x < -tri[2].clip.w) ||
        (tri[0].clip.x >  tri[0].clip.w && tri[1].clip.x >  tri[1].clip.w && tri[2].clip.x >  tri[2].clip.w) ||
        (tri[0].clip.y < -tri[0].clip.w && tri[1].clip.y < -tri[1].clip.w && tri[2].clip.y < -tri[2].clip.w) ||
        (tri[0].clip.y >  tri[0].clip.w && tri[1].clip.y >  tri[1].clip.w && tri[2].clip.y >  tri[2].clip.w) ||
        (tri[0].clip.z >  tri[0].clip.w && tri[1].clip.z >  tri[1].clip.w && tri[2].clip.z >  tri[2].clip.w))
        return;

    gl_xvert_t clipped[4];
    int n = clip_near(tri, clipped);
    if (n >= 3) {
        if (!hw_queue_triangle(ctx, &clipped[0], &clipped[1], &clipped[2])) {
            if (ctx->hw_accel && !ctx->shadow_pass)
                gl_hw_mark_cpu_write(ctx);
            raster_triangle(ctx, &clipped[0], &clipped[1], &clipped[2]);
        }
    }
    if (n == 4) {
        if (!hw_queue_triangle(ctx, &clipped[0], &clipped[2], &clipped[3])) {
            if (ctx->hw_accel && !ctx->shadow_pass)
                gl_hw_mark_cpu_write(ctx);
            raster_triangle(ctx, &clipped[0], &clipped[2], &clipped[3]);
        }
    }
}

void gl_submit_line(gl_context_t *ctx, const gl_vertex_t *a,
                    const gl_vertex_t *b, const gl_mat4_t *mvp)
{
    if (!ctx || ctx->shadow_pass)
        return;
    gl_vec4_t ca = gl_mat4_mul_vec4(*mvp, (gl_vec4_t){a->pos.x, a->pos.y, a->pos.z, 1.0f});
    gl_vec4_t cb = gl_mat4_mul_vec4(*mvp, (gl_vec4_t){b->pos.x, b->pos.y, b->pos.z, 1.0f});
    if (ca.w <= 1e-4f || cb.w <= 1e-4f)
        return;
    int x0 = ctx->vp_x + (int)((ca.x / ca.w * 0.5f + 0.5f) * ctx->vp_w);
    int y0 = ctx->vp_y + (int)((0.5f - ca.y / ca.w * 0.5f) * ctx->vp_h);
    int x1 = ctx->vp_x + (int)((cb.x / cb.w * 0.5f + 0.5f) * ctx->vp_w);
    int y1 = ctx->vp_y + (int)((0.5f - cb.y / cb.w * 0.5f) * ctx->vp_h);
    glDrawLine2D(x0, y0, x1, y1, a->color);
}

/* Fast shadow map sampling: returns 1.0 = lit, 0.0 = shadowed */
GLfloat glSampleShadow(const gl_context_t *ctx, gl_vec3_t world_pos, GLfloat bias)
{
    if (!ctx || !ctx->has_shadow_map || !ctx->shadow_depth || !ctx->shadow_size)
        return 1.0f;
    const GLfloat *m = ctx->shadow_vp.m;
    GLfloat wx = world_pos.x, wy = world_pos.y, wz = world_pos.z;
    GLfloat lx = m[0]*wx + m[4]*wy + m[8]*wz  + m[12];
    GLfloat ly = m[1]*wx + m[5]*wy + m[9]*wz  + m[13];
    GLfloat lz = m[2]*wx + m[6]*wy + m[10]*wz + m[14];
    GLfloat lw = m[3]*wx + m[7]*wy + m[11]*wz + m[15];
    if (lw <= 1e-4f)
        return 1.0f;
    if (lw != 1.0f) {
        GLfloat invw = 1.0f / lw;
        lx *= invw; ly *= invw; lz *= invw;
    }
    GLfloat u = lx * 0.5f + 0.5f;
    GLfloat v = 0.5f - ly * 0.5f;
    GLfloat z = lz * 0.5f + 0.5f - bias;
    if (u < 0.0f || u >= 1.0f || v < 0.0f || v >= 1.0f || z <= 0.0f || z >= 1.0f)
        return 1.0f;
    int sz = (int)ctx->shadow_size;
    int ix = (int)(u * (GLfloat)(sz - 1));
    int iy = (int)(v * (GLfloat)(sz - 1));
    uint16_t dz = (uint16_t)(z * 65535.0f);
    const uint16_t *row = ctx->shadow_depth + iy * sz;
    int lit = (dz <= row[ix]);
    if (ix + 1 < sz)
        lit += (dz <= row[ix + 1]);
    else
        lit += lit;
    return (GLfloat)lit * 0.5f;
}

void glDrawSkybox(gl_skybox_shader_t shader, const void *uniforms,
                  gl_vec3_t cam_right, gl_vec3_t cam_up, gl_vec3_t cam_fwd, GLfloat tan_half_fov)
{
    if (!gl_cur || !gl_cur->color || !shader)
        return;
    gl_hw_mark_cpu_write(gl_cur);
    int w = (int)gl_cur->width, h = (int)gl_cur->height;
    GLfloat aspect = (GLfloat)w / (GLfloat)(h > 0 ? h : 1);
    GLfloat scale_x = tan_half_fov * aspect;
    GLfloat scale_y = tan_half_fov;
    GLfloat inv_w = 2.0f / (GLfloat)w;
    GLfloat inv_h = 2.0f / (GLfloat)h;
    gl_vec3_t step_x = gl_vec3_scale(cam_right, 2.0f * inv_w * scale_x);
    for (int y = 0; y < h; y += 2) {
        GLfloat ndcy = (1.0f - ((GLfloat)y + 1.0f) * inv_h) * scale_y;
        gl_vec3_t dir = gl_vec3_add(
            gl_vec3_add(cam_fwd, gl_vec3_scale(cam_up, ndcy)),
            gl_vec3_scale(cam_right, (inv_w - 1.0f) * scale_x));
        uint32_t *dst0 = gl_cur->color + y * w;
        uint32_t *dst1 = (y + 1 < h) ? (dst0 + w) : NULL;
        for (int x = 0; x < w; x += 2) {
            uint32_t c = shader(dir, uniforms) | 0xFF000000u;
            dst0[x] = c;
            if (x + 1 < w) dst0[x + 1] = c;
            if (dst1) {
                dst1[x] = c;
                if (x + 1 < w) dst1[x + 1] = c;
            }
            dir.x += step_x.x;
            dir.y += step_x.y;
            dir.z += step_x.z;
        }
    }
}

void glRunFullscreenShader(gl_screen_shader_t shader, const void *uniforms, unsigned step)
{
    if (!gl_cur || !gl_cur->color || !shader)
        return;
    gl_hw_mark_cpu_write(gl_cur);
    int w = (int)gl_cur->width, h = (int)gl_cur->height;
    int s = (step <= 1) ? 1 : (int)step;
    if (s == 1) {
        for (int y = 0; y < h; y++) {
            uint32_t *row = gl_cur->color + y * w;
            for (int x = 0; x < w; x++)
                row[x] = shader(x, y, w, h, uniforms) | 0xFF000000u;
        }
        return;
    }
    for (int y = 0; y < h; y += s) {
        for (int x = 0; x < w; x += s) {
            uint32_t col = shader(x, y, w, h, uniforms) | 0xFF000000u;
            int yend = (y + s < h) ? y + s : h;
            int xend = (x + s < w) ? x + s : w;
            for (int py = y; py < yend; py++) {
                uint32_t *row = gl_cur->color + py * w;
                for (int px = x; px < xend; px++)
                    row[px] = col;
            }
        }
    }
}

/* --- 2D / Pixel-Art / HUD helpers --- */
void glDrawRect(int x, int y, int w, int h, uint32_t argb)
{
    if (!gl_cur || !gl_cur->color || w <= 0 || h <= 0)
        return;
    gl_hw_mark_cpu_write(gl_cur);
    int bw = (int)gl_cur->width, bh = (int)gl_cur->height;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > bw ? bw : x + w;
    int y1 = y + h > bh ? bh : y + h;
    uint32_t col = argb | 0xFF000000u;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = gl_cur->color + py * bw;
        for (int px = x0; px < x1; px++)
            row[px] = col;
    }
}

void glDrawRectBlend(int x, int y, int w, int h, uint32_t argb)
{
    if (!gl_cur || !gl_cur->color || w <= 0 || h <= 0)
        return;
    gl_hw_mark_cpu_write(gl_cur);
    int bw = (int)gl_cur->width, bh = (int)gl_cur->height;
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > bw ? bw : x + w;
    int y1 = y + h > bh ? bh : y + h;
    for (int py = y0; py < y1; py++) {
        uint32_t *row = gl_cur->color + py * bw;
        for (int px = x0; px < x1; px++)
            row[px] = gl_blend_argb(row[px], argb);
    }
}

void glDrawLine2D(int x0, int y0, int x1, int y1, uint32_t argb)
{
    if (!gl_cur || !gl_cur->color)
        return;
    gl_hw_mark_cpu_write(gl_cur);
    int bw = (int)gl_cur->width, bh = (int)gl_cur->height;
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    uint32_t col = argb | 0xFF000000u;
    for (;;) {
        if (x0 >= 0 && x0 < bw && y0 >= 0 && y0 < bh)
            gl_cur->color[y0 * bw + x0] = col;
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void glDrawSprite(int x, int y, int scale, const uint32_t *pixels, int sw, int sh)
{
    if (!gl_cur || !gl_cur->color || !pixels || scale <= 0 || sw <= 0 || sh <= 0)
        return;
    gl_hw_mark_cpu_write(gl_cur);
    int bw = (int)gl_cur->width, bh = (int)gl_cur->height;
    for (int sy = 0; sy < sh; sy++) {
        for (int sx = 0; sx < sw; sx++) {
            uint32_t c = pixels[sy * sw + sx];
            unsigned a = c >> 24;
            if (!a)
                continue;
            int dx0 = x + sx * scale;
            int dy0 = y + sy * scale;
            for (int py = 0; py < scale; py++) {
                int yy = dy0 + py;
                if (yy < 0 || yy >= bh) continue;
                uint32_t *row = gl_cur->color + yy * bw;
                for (int px = 0; px < scale; px++) {
                    int xx = dx0 + px;
                    if (xx < 0 || xx >= bw) continue;
                    row[xx] = (a >= 255u) ? (c | 0xFF000000u) : gl_blend_argb(row[xx], c);
                }
            }
        }
    }
}

/* Compact 5x7 ASCII bitmap font for zero-dependency HUD overlays */
static const uint8_t hud_font[96][7] = {
    [' '-32] = {0x00,0x00,0x00,0x00,0x00,0x00,0x00},
    ['!'-32] = {0x04,0x04,0x04,0x04,0x04,0x00,0x04},
    ['#'-32] = {0x0A,0x1F,0x0A,0x0A,0x1F,0x0A,0x00},
    ['%'-32] = {0x18,0x19,0x02,0x04,0x08,0x13,0x03},
    ['('-32] = {0x02,0x04,0x08,0x08,0x08,0x04,0x02},
    [')'-32] = {0x08,0x04,0x02,0x02,0x02,0x04,0x08},
    ['+'-32] = {0x00,0x04,0x04,0x1F,0x04,0x04,0x00},
    [','-32] = {0x00,0x00,0x00,0x00,0x00,0x04,0x08},
    ['-'-32] = {0x00,0x00,0x00,0x1F,0x00,0x00,0x00},
    ['.'-32] = {0x00,0x00,0x00,0x00,0x00,0x06,0x06},
    ['/'-32] = {0x01,0x02,0x02,0x04,0x08,0x08,0x10},
    ['0'-32] = {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E},
    ['1'-32] = {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},
    ['2'-32] = {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F},
    ['3'-32] = {0x0E,0x11,0x01,0x06,0x01,0x11,0x0E},
    ['4'-32] = {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},
    ['5'-32] = {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},
    ['6'-32] = {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},
    ['7'-32] = {0x1F,0x01,0x02,0x04,0x08,0x08,0x08},
    ['8'-32] = {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},
    ['9'-32] = {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},
    [':'-32] = {0x00,0x06,0x06,0x00,0x06,0x06,0x00},
    ['='-32] = {0x00,0x00,0x1F,0x00,0x1F,0x00,0x00},
    ['['-32] = {0x0E,0x08,0x08,0x08,0x08,0x08,0x0E},
    [']'-32] = {0x0E,0x02,0x02,0x02,0x02,0x02,0x0E},
    ['|'-32] = {0x04,0x04,0x04,0x04,0x04,0x04,0x04},
    ['A'-32] = {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['B'-32] = {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E},
    ['C'-32] = {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E},
    ['D'-32] = {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C},
    ['E'-32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F},
    ['F'-32] = {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10},
    ['G'-32] = {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F},
    ['H'-32] = {0x11,0x11,0x11,0x1F,0x11,0x11,0x11},
    ['I'-32] = {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E},
    ['J'-32] = {0x07,0x02,0x02,0x02,0x02,0x12,0x0C},
    ['K'-32] = {0x11,0x12,0x14,0x18,0x14,0x12,0x11},
    ['L'-32] = {0x10,0x10,0x10,0x10,0x10,0x10,0x1F},
    ['M'-32] = {0x11,0x1B,0x15,0x15,0x11,0x11,0x11},
    ['N'-32] = {0x11,0x19,0x15,0x13,0x11,0x11,0x11},
    ['O'-32] = {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['P'-32] = {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10},
    ['Q'-32] = {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D},
    ['R'-32] = {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11},
    ['S'-32] = {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E},
    ['T'-32] = {0x1F,0x04,0x04,0x04,0x04,0x04,0x04},
    ['U'-32] = {0x11,0x11,0x11,0x11,0x11,0x11,0x0E},
    ['V'-32] = {0x11,0x11,0x11,0x11,0x11,0x0A,0x04},
    ['W'-32] = {0x11,0x11,0x11,0x15,0x15,0x1B,0x11},
    ['X'-32] = {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11},
    ['Y'-32] = {0x11,0x11,0x0A,0x04,0x04,0x04,0x04},
    ['Z'-32] = {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F},
    ['a'-32] = {0x00,0x00,0x0E,0x01,0x0F,0x11,0x0F},
    ['b'-32] = {0x10,0x10,0x1E,0x11,0x11,0x11,0x1E},
    ['c'-32] = {0x00,0x00,0x0E,0x10,0x10,0x11,0x0E},
    ['d'-32] = {0x01,0x01,0x0F,0x11,0x11,0x11,0x0F},
    ['e'-32] = {0x00,0x00,0x0E,0x11,0x1F,0x10,0x0E},
    ['f'-32] = {0x06,0x08,0x1C,0x08,0x08,0x08,0x08},
    ['g'-32] = {0x00,0x00,0x0F,0x11,0x0F,0x01,0x0E},
    ['h'-32] = {0x10,0x10,0x1E,0x11,0x11,0x11,0x11},
    ['i'-32] = {0x04,0x00,0x0C,0x04,0x04,0x04,0x0E},
    ['j'-32] = {0x02,0x00,0x06,0x02,0x02,0x12,0x0C},
    ['k'-32] = {0x10,0x10,0x12,0x14,0x18,0x14,0x12},
    ['l'-32] = {0x0C,0x04,0x04,0x04,0x04,0x04,0x0E},
    ['m'-32] = {0x00,0x00,0x1A,0x15,0x15,0x11,0x11},
    ['n'-32] = {0x00,0x00,0x1E,0x11,0x11,0x11,0x11},
    ['o'-32] = {0x00,0x00,0x0E,0x11,0x11,0x11,0x0E},
    ['p'-32] = {0x00,0x00,0x1E,0x11,0x1E,0x10,0x10},
    ['q'-32] = {0x00,0x00,0x0F,0x11,0x0F,0x01,0x01},
    ['r'-32] = {0x00,0x00,0x16,0x19,0x10,0x10,0x10},
    ['s'-32] = {0x00,0x00,0x0E,0x10,0x0E,0x01,0x1E},
    ['t'-32] = {0x08,0x08,0x1E,0x08,0x08,0x09,0x06},
    ['u'-32] = {0x00,0x00,0x11,0x11,0x11,0x13,0x0D},
    ['v'-32] = {0x00,0x00,0x11,0x11,0x11,0x0A,0x04},
    ['w'-32] = {0x00,0x00,0x11,0x11,0x15,0x15,0x0A},
    ['x'-32] = {0x00,0x00,0x11,0x0A,0x04,0x0A,0x11},
    ['y'-32] = {0x00,0x00,0x11,0x11,0x0F,0x01,0x0E},
    ['z'-32] = {0x00,0x00,0x1F,0x02,0x04,0x08,0x1F},
};

void glDrawText(int x, int y, const char *text, uint32_t argb, uint32_t bg_argb)
{
    if (!gl_cur || !gl_cur->color || !text)
        return;
    gl_hw_mark_cpu_write(gl_cur);
    int len = 0;
    while (text[len]) len++;
    if (bg_argb >> 24)
        glDrawRectBlend(x - 3, y - 2, len * 6 + 5, 11, bg_argb);
    int bw = (int)gl_cur->width, bh = (int)gl_cur->height;
    uint32_t fg = argb | 0xFF000000u;
    for (int i = 0; i < len; i++) {
        unsigned ch = (unsigned char)text[i];
        if (ch < 32 || ch >= 127) ch = ' ';
        const uint8_t *g = hud_font[ch - 32];
        int gx = x + i * 6;
        for (int r = 0; r < 7; r++) {
            int yy = y + r;
            if (yy < 0 || yy >= bh) continue;
            uint32_t *row = gl_cur->color + yy * bw;
            uint8_t bits = g[r];
            for (int c = 0; c < 5; c++) {
                if (bits & (16u >> c)) {
                    int xx = gx + c;
                    if (xx >= 0 && xx < bw)
                        row[xx] = fg;
                }
            }
        }
    }
}
