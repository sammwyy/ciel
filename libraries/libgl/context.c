#include "internal.h"
#include <ciel/api.h>
#include <ciel/desktop.h>
#include <ciel/syscall.h>
#include <stdlib.h>
#include <string.h>

gl_context_t *gl_cur = NULL;

static inline uint32_t f32_bits(GLfloat f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

uint32_t gl_hw_current_flags(const gl_context_t *ctx)
{
    uint32_t f = 0;
    if (ctx->depth_test && ctx->depth) f |= CIEL_GPU3D_F_DEPTH_TEST;
    if (ctx->depth_write && ctx->depth) f |= CIEL_GPU3D_F_DEPTH_WRITE;
    if (ctx->cull_face) {
        if (ctx->cull_mode == GL_BACK) f |= CIEL_GPU3D_F_CULL_BACK;
        else if (ctx->cull_mode == GL_FRONT) f |= CIEL_GPU3D_F_CULL_FRONT;
    }
    if (ctx->front_face == GL_CW) f |= CIEL_GPU3D_F_FRONT_CW;
    if (ctx->blend) f |= CIEL_GPU3D_F_BLEND;
    if (ctx->wireframe) f |= CIEL_GPU3D_F_WIREFRAME;
    return f;
}

bool gl_hw_can_raster(const gl_context_t *ctx)
{
    return ctx && ctx->hw_accel && ctx->color && !ctx->shadow_pass &&
           !ctx->frag_shader && !(ctx->texture_2d && ctx->bound_tex) &&
           ctx->width <= CIEL_GPU3D_MAX_WIDTH &&
           ctx->height <= CIEL_GPU3D_MAX_HEIGHT &&
           (uint64_t)ctx->width * ctx->height <= CIEL_GPU3D_MAX_PIXELS &&
           ctx->vp_x == 0 && ctx->vp_y == 0 &&
           ctx->vp_w == (int)ctx->width && ctx->vp_h == (int)ctx->height &&
           (!ctx->blend || (ctx->blend_src == GL_SRC_ALPHA &&
                            ctx->blend_dst == GL_ONE_MINUS_SRC_ALPHA));
}

void gl_hw_mark_cpu_write(gl_context_t *ctx)
{
    if (!ctx || !ctx->hw_accel)
        return;
    if (!ctx->hw_count && !ctx->hw_dirty_rt && ctx->hw_clear_color) {
        size_t n = (size_t)ctx->width * ctx->height;
        uint32_t cc = ctx->clear_color;
        for (size_t i = 0; i < n; i++)
            ctx->color[i] = cc;
        ctx->hw_clear_color = false;
        ctx->hw_need_upload = true;
        return;
    }
    if (ctx->hw_count || ctx->hw_clear_color || ctx->hw_dirty_rt)
        gl_hw_flush(ctx);
    ctx->hw_need_upload = true;
}

void gl_hw_flush_ex(gl_context_t *ctx, bool readback)
{
    if (!ctx || !ctx->hw_accel)
        return;
    bool has_work = ctx->hw_count || ctx->hw_clear_color || ctx->hw_clear_depth;
    if (!has_work && !(readback && ctx->hw_dirty_rt))
        return;

    uint32_t flags = ctx->hw_state_flags;
    if (ctx->hw_clear_color)
        flags |= CIEL_GPU3D_F_CLEAR_COLOR;
    else if (ctx->hw_need_upload)
        flags |= CIEL_GPU3D_F_UPLOAD_COLOR;
    if (ctx->hw_clear_depth)
        flags |= CIEL_GPU3D_F_CLEAR_DEPTH;
    if (!readback)
        flags |= CIEL_GPU3D_F_NO_READBACK;

    uint32_t cc = ctx->clear_color;
    GLfloat hw = (GLfloat)ctx->width * 0.5f;
    GLfloat hh = (GLfloat)ctx->height * 0.5f;
    ciel_gpu3d_submit_t req = {
        .width = ctx->width,
        .height = ctx->height,
        .clear_color = cc,
        .clear_rgba = {
            f32_bits(((cc >> 16) & 255u) * (1.0f / 255.0f)),
            f32_bits(((cc >> 8)  & 255u) * (1.0f / 255.0f)),
            f32_bits((cc & 255u) * (1.0f / 255.0f)),
            f32_bits(((cc >> 24) & 255u) * (1.0f / 255.0f)),
        },
        .vp_scale = { f32_bits(hw), f32_bits(-hh), f32_bits(0.5f) },
        .vp_trans = { f32_bits(hw), f32_bits(hh),  f32_bits(0.5f) },
        .flags = flags,
        .vertex_count = ctx->hw_count,
        .vertices_addr = (uint32_t)(uintptr_t)ctx->hw_verts,
        .pixels_addr = (uint32_t)(uintptr_t)ctx->color,
    };

    bool had_clear_c = ctx->hw_clear_color;
    bool had_clear_d = ctx->hw_clear_depth;
    ctx->hw_count = 0;
    ctx->hw_clear_color = false;
    ctx->hw_clear_depth = false;

    if (ciel_ioctl(0, CIEL_IOCTL_GPU3D_SUBMIT, (uintptr_t)&req) == 0) {
        ctx->hw_need_upload = false;
        ctx->hw_dirty_rt = !readback;
        return;
    }

    /* Hardware 3D failed at runtime: drop back cleanly to CPU software rasterizer. */
    ctx->hw_accel = false;
    ctx->hw_need_upload = false;
    ctx->hw_dirty_rt = false;
    strcpy(ctx->hw_renderer, "Software (CPU)");
    size_t n = (size_t)ctx->width * ctx->height;
    if (had_clear_c && ctx->color) {
        for (size_t i = 0; i < n; i++)
            ctx->color[i] = cc;
    }
    if (had_clear_d && ctx->depth)
        memset(ctx->depth, 0xFF, n * sizeof(uint16_t));
}

void gl_hw_flush(gl_context_t *ctx)
{
    gl_hw_flush_ex(ctx, true);
}

gl_context_t *glCreateContext(unsigned width, unsigned height, unsigned flags)
{
    if (!width || !height || width > 1920 || height > 1200)
        return NULL;
    gl_context_t *ctx = calloc(1, sizeof(*ctx));
    if (!ctx)
        return NULL;
    ctx->flags = flags;
    ctx->configured_handle = -1;
    ctx->color = malloc((size_t)width * height * sizeof(uint32_t));
    if (!ctx->color) {
        free(ctx);
        return NULL;
    }
    ctx->tile_buf = malloc(64u * 64u * sizeof(uint32_t));
    if (!ctx->tile_buf) {
        free(ctx->color);
        free(ctx);
        return NULL;
    }
    if (flags & GL_CTX_DEPTH) {
        ctx->depth = malloc((size_t)width * height * sizeof(uint16_t));
        if (!ctx->depth) {
            free(ctx->tile_buf);
            free(ctx->color);
            free(ctx);
            return NULL;
        }
    }
    if (flags & (GL_CTX_SHADOW_128 | GL_CTX_SHADOW_256)) {
        ctx->shadow_size = (flags & GL_CTX_SHADOW_256) ? 256u : 128u;
        ctx->shadow_depth = malloc((size_t)ctx->shadow_size * ctx->shadow_size * sizeof(uint16_t));
        if (!ctx->shadow_depth)
            ctx->shadow_size = 0;
    }
    ctx->width = width;
    ctx->height = height;
    ctx->vp_x = 0;
    ctx->vp_y = 0;
    ctx->vp_w = (int)width;
    ctx->vp_h = (int)height;
    ctx->clear_color = 0xFF000000u;
    ctx->depth_write = true;
    ctx->cull_mode = GL_BACK;
    ctx->front_face = GL_CCW;
    ctx->blend_src = GL_SRC_ALPHA;
    ctx->blend_dst = GL_ONE_MINUS_SRC_ALPHA;
    ctx->light_dir = gl_vec3_norm(gl_vec3(0.4f, 0.85f, 0.45f));
    ctx->ambient = gl_vec3(0.22f, 0.24f, 0.28f);
    ctx->matrix_mode = GL_MODELVIEW;
    ctx->mv_stack[0] = gl_mat4_identity();
    ctx->proj_stack[0] = gl_mat4_identity();
    ctx->cur_color = (gl_vec4_t){1.0f, 1.0f, 1.0f, 1.0f};
    ctx->cur_normal = (gl_vec3_t){0.0f, 0.0f, 1.0f};
    strcpy(ctx->hw_renderer, "Software (CPU)");
    ciel_gpu_info_t ginfo;
    if (ciel_ioctl(0, CIEL_IOCTL_GPU_INFO, (uintptr_t)&ginfo) == 0 &&
        (ginfo.flags & CIEL_GPU_FLAG_ACCEL_3D)) {
        ctx->hw_cap = GL_HW_BATCH_MAX;
        ctx->hw_verts = malloc(ctx->hw_cap * sizeof(ciel_gpu3d_vert_t));
        if (!ctx->hw_verts) {
            ctx->hw_cap = GL_HW_BATCH_MIN;
            ctx->hw_verts = malloc(ctx->hw_cap * sizeof(ciel_gpu3d_vert_t));
        }
        if (ctx->hw_verts) {
            ctx->hw_accel = true;
            ctx->hw_need_upload = true;
            strncpy(ctx->hw_renderer,
                    ginfo.renderer_3d[0] ? ginfo.renderer_3d : "GPU 3D",
                    sizeof(ctx->hw_renderer) - 1);
            ctx->hw_renderer[sizeof(ctx->hw_renderer) - 1] = '\0';
        }
    }
    gl_cur = ctx;
    return ctx;
}

void glDestroyContext(gl_context_t *ctx)
{
    if (!ctx)
        return;
    if (gl_cur == ctx)
        gl_cur = NULL;
    free(ctx->hw_verts);
    free(ctx->color);
    free(ctx->depth);
    free(ctx->tile_buf);
    free(ctx->shadow_depth);
    free(ctx);
}

void glMakeCurrent(gl_context_t *ctx) { gl_cur = ctx; }
gl_context_t *glGetCurrentContext(void) { return gl_cur; }
unsigned glGetWidth(const gl_context_t *ctx) { return ctx ? ctx->width : 0; }
unsigned glGetHeight(const gl_context_t *ctx) { return ctx ? ctx->height : 0; }
uint32_t *glGetColorBuffer(gl_context_t *ctx)
{
    if (ctx && ctx->hw_accel)
        gl_hw_mark_cpu_write(ctx);
    return ctx ? ctx->color : NULL;
}
uint16_t *glGetDepthBuffer(gl_context_t *ctx) { return ctx ? ctx->depth : NULL; }
unsigned glGetLastTriangles(const gl_context_t *ctx) { return ctx ? ctx->last_triangles : 0; }
bool glIsHardwareAccelerated(const gl_context_t *ctx) { return ctx && ctx->hw_accel; }
const char *glGetRendererString(const gl_context_t *ctx)
{
    return (ctx && ctx->hw_renderer[0]) ? ctx->hw_renderer : "Software (CPU)";
}

uint32_t glGetTicksMs(void)
{
    ciel_system_info_t info;
    return ciel_sysinfo(&info) ? 0u : info.uptime_ms;
}

bool glIsLowMemory(void)
{
    ciel_system_info_t info;
    return !ciel_sysinfo(&info) && info.memory_total_kib <= 12288u;
}

int glResizeContext(gl_context_t *ctx, unsigned width, unsigned height)
{
    if (!ctx || !width || !height || width > 1920 || height > 1200)
        return -1;
    if (ctx->width == width && ctx->height == height)
        return 0;
    uint32_t *nc = malloc((size_t)width * height * sizeof(uint32_t));
    if (!nc)
        return -1;
    uint16_t *nd = NULL;
    if (ctx->flags & GL_CTX_DEPTH) {
        nd = malloc((size_t)width * height * sizeof(uint16_t));
        if (!nd) {
            free(nc);
            return -1;
        }
    }
    free(ctx->color);
    free(ctx->depth);
    ctx->color = nc;
    ctx->depth = nd;
    ctx->width = width;
    ctx->height = height;
    ctx->vp_x = 0;
    ctx->vp_y = 0;
    ctx->vp_w = (int)width;
    ctx->vp_h = (int)height;
    ctx->hw_count = 0;
    ctx->hw_clear_color = false;
    ctx->hw_clear_depth = false;
    ctx->hw_need_upload = true;
    ctx->hw_dirty_rt = false;
    return 0;
}

static int ensure_surface(gl_context_t *ctx, int gui_handle, unsigned w, unsigned h)
{
    if (ctx->configured_handle != gui_handle ||
        ctx->configured_w != w || ctx->configured_h != h) {
        if (ciel_gui_surface_config(gui_handle, w, h) < 0)
            return -1;
        ctx->configured_handle = gui_handle;
        ctx->configured_w = w;
        ctx->configured_h = h;
    }
    return ciel_gui_surface_update(gui_handle, CIEL_FRAME_BEGIN);
}

static int upload_context_tiles(gl_context_t *ctx, int gui_handle, unsigned commit_cmd)
{
    unsigned w = ctx->width, h = ctx->height;
    if (ensure_surface(ctx, gui_handle, w, h) < 0)
        return -1;
    uint32_t *tile = ctx->tile_buf;
    for (unsigned ty = 0; ty < h; ty += 64) {
        unsigned th = (ty + 64 <= h) ? 64u : (h - ty);
        for (unsigned tx = 0; tx < w; tx += 64) {
            unsigned tw = (tx + 64 <= w) ? 64u : (w - tx);
            for (unsigned r = 0; r < th; r++)
                memcpy(tile + r * tw, ctx->color + (ty + r) * w + tx, tw * sizeof(uint32_t));
            if (ciel_gui_surface_tile(gui_handle, tx, ty, tw, th, tile) < 0) {
                ciel_gui_surface_update(gui_handle, CIEL_FRAME_CANCEL);
                return -1;
            }
        }
    }
    return ciel_gui_surface_update(gui_handle, commit_cmd);
}

int glSwapBuffers(int gui_handle)
{
    if (!gl_cur || !gl_cur->color || !gl_cur->tile_buf || gui_handle < 0)
        return -1;
    gl_hw_flush(gl_cur);
    gl_cur->last_triangles = gl_cur->frame_triangles;
    gl_cur->frame_triangles = 0;
    return upload_context_tiles(gl_cur, gui_handle, CIEL_FRAME_COMMIT);
}

int glSwapBuffersScaled(int gui_handle, unsigned dst_w, unsigned dst_h)
{
    if (!gl_cur || !gl_cur->color || !gl_cur->tile_buf || gui_handle < 0 || !dst_w || !dst_h)
        return -1;
    gl_hw_flush(gl_cur);
    gl_cur->last_triangles = gl_cur->frame_triangles;
    gl_cur->frame_triangles = 0;
    unsigned sw = gl_cur->width, sh = gl_cur->height;
    if (sw <= dst_w && sh <= dst_h) {
        unsigned cmd = (sw == dst_w && sh == dst_h)
                           ? CIEL_FRAME_COMMIT
                           : CIEL_FRAME_COMMIT_SCALED;
        return upload_context_tiles(gl_cur, gui_handle, cmd);
    }
    if (ensure_surface(gl_cur, gui_handle, dst_w, dst_h) < 0)
        return -1;
    uint32_t *tile = gl_cur->tile_buf;
    for (unsigned ty = 0; ty < dst_h; ty += 64) {
        unsigned th = (ty + 64 <= dst_h) ? 64u : (dst_h - ty);
        for (unsigned tx = 0; tx < dst_w; tx += 64) {
            unsigned tw = (tx + 64 <= dst_w) ? 64u : (dst_w - tx);
            for (unsigned r = 0; r < th; r++) {
                unsigned sy = (ty + r) * sh / dst_h;
                const uint32_t *srow = gl_cur->color + sy * sw;
                uint32_t *drow = tile + r * tw;
                for (unsigned c = 0; c < tw; c++)
                    drow[c] = srow[(tx + c) * sw / dst_w];
            }
            if (ciel_gui_surface_tile(gui_handle, tx, ty, tw, th, tile) < 0) {
                ciel_gui_surface_update(gui_handle, CIEL_FRAME_CANCEL);
                return -1;
            }
        }
    }
    return ciel_gui_surface_update(gui_handle, CIEL_FRAME_COMMIT);
}

void glViewport(GLint x, GLint y, GLsizei width, GLsizei height)
{
    if (!gl_cur || width <= 0 || height <= 0)
        return;
    gl_cur->vp_x = x;
    gl_cur->vp_y = y;
    gl_cur->vp_w = width;
    gl_cur->vp_h = height;
}

void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    if (gl_cur)
        gl_cur->clear_color = gl_pack_rgba(r, g, b, a);
}

void glClear(GLbitfield mask)
{
    if (!gl_cur)
        return;
    if (gl_cur->hw_accel && gl_hw_can_raster(gl_cur)) {
        if (gl_cur->hw_count)
            gl_hw_flush_ex(gl_cur, false);
        if (mask & GL_COLOR_BUFFER_BIT) {
            gl_cur->hw_clear_color = true;
            gl_cur->hw_need_upload = false;
            gl_cur->hw_dirty_rt = false;
        }
        if (mask & GL_DEPTH_BUFFER_BIT)
            gl_cur->hw_clear_depth = true;
        return;
    }
    gl_hw_flush(gl_cur);
    size_t n = (size_t)gl_cur->width * gl_cur->height;
    if ((mask & GL_COLOR_BUFFER_BIT) && gl_cur->color) {
        uint32_t cc = gl_cur->clear_color;
        uint32_t *p = gl_cur->color;
        for (size_t i = 0; i < n; i++)
            p[i] = cc;
    }
    if ((mask & GL_DEPTH_BUFFER_BIT) && gl_cur->depth) {
        memset(gl_cur->depth, 0xFF, n * sizeof(uint16_t));
    }
}

void glEnable(GLenum cap)
{
    if (!gl_cur) return;
    if (gl_cur->hw_count) gl_hw_flush_ex(gl_cur, false);
    switch (cap) {
    case GL_DEPTH_TEST: gl_cur->depth_test = true; break;
    case GL_CULL_FACE:  gl_cur->cull_face = true; break;
    case GL_BLEND:      gl_cur->blend = true; break;
    case GL_LIGHTING:   gl_cur->lighting = true; break;
    case GL_TEXTURE_2D: gl_cur->texture_2d = true; break;
    case GL_WIREFRAME:  gl_cur->wireframe = true; break;
    default: break;
    }
}

void glDisable(GLenum cap)
{
    if (!gl_cur) return;
    if (gl_cur->hw_count) gl_hw_flush_ex(gl_cur, false);
    switch (cap) {
    case GL_DEPTH_TEST: gl_cur->depth_test = false; break;
    case GL_CULL_FACE:  gl_cur->cull_face = false; break;
    case GL_BLEND:      gl_cur->blend = false; break;
    case GL_LIGHTING:   gl_cur->lighting = false; break;
    case GL_TEXTURE_2D: gl_cur->texture_2d = false; break;
    case GL_WIREFRAME:  gl_cur->wireframe = false; break;
    default: break;
    }
}

void glCullFace(GLenum mode) { if (gl_cur) { if (gl_cur->hw_count) gl_hw_flush_ex(gl_cur, false); gl_cur->cull_mode = mode; } }
void glFrontFace(GLenum mode) { if (gl_cur) { if (gl_cur->hw_count) gl_hw_flush_ex(gl_cur, false); gl_cur->front_face = mode; } }
void glBlendFunc(GLenum s, GLenum d) { if (gl_cur) { if (gl_cur->hw_count) gl_hw_flush_ex(gl_cur, false); gl_cur->blend_src = s; gl_cur->blend_dst = d; } }
void glDepthMask(GLboolean flag) { if (gl_cur) { if (gl_cur->hw_count) gl_hw_flush_ex(gl_cur, false); gl_cur->depth_write = (flag != 0); } }
void glBindTexture2D(const gl_texture_t *tex) { if (gl_cur) { if (gl_cur->hw_count) gl_hw_flush_ex(gl_cur, false); gl_cur->bound_tex = tex; } }

void glUseFragmentShader(gl_frag_shader_t shader, const void *uniforms)
{
    if (!gl_cur) return;
    if (gl_cur->hw_count || (shader && gl_cur->hw_dirty_rt))
        gl_hw_flush_ex(gl_cur, shader != NULL);
    gl_cur->frag_shader = shader;
    gl_cur->frag_uniforms = uniforms;
}

void glSetLightDir(GLfloat x, GLfloat y, GLfloat z)
{
    if (gl_cur)
        gl_cur->light_dir = gl_vec3_norm(gl_vec3(x, y, z));
}

void glSetAmbient(GLfloat r, GLfloat g, GLfloat b)
{
    if (gl_cur)
        gl_cur->ambient = gl_vec3(r, g, b);
}

void glBeginShadowPass(const gl_mat4_t *light_vp)
{
    if (!gl_cur || !gl_cur->shadow_depth || !gl_cur->shadow_size || !light_vp)
        return;
    gl_cur->shadow_vp = *light_vp;
    gl_cur->shadow_pass = true;
    gl_cur->has_shadow_map = true;
    memset(gl_cur->shadow_depth, 0xFF,
           (size_t)gl_cur->shadow_size * gl_cur->shadow_size * sizeof(uint16_t));
}

void glEndShadowPass(void)
{
    if (gl_cur)
        gl_cur->shadow_pass = false;
}

void glBegin(GLenum mode)
{
    if (!gl_cur || gl_cur->in_begin)
        return;
    gl_cur->in_begin = true;
    gl_cur->prim_mode = mode;
    gl_cur->imm_count = 0;
}

void glColor3f(GLfloat r, GLfloat g, GLfloat b)
{
    if (gl_cur)
        gl_cur->cur_color = (gl_vec4_t){r, g, b, 1.0f};
}

void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    if (gl_cur)
        gl_cur->cur_color = (gl_vec4_t){r, g, b, a};
}

void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a)
{
    if (gl_cur)
        gl_cur->cur_color = (gl_vec4_t){r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f};
}

void glNormal3f(GLfloat x, GLfloat y, GLfloat z)
{
    if (gl_cur)
        gl_cur->cur_normal = gl_vec3(x, y, z);
}

void glTexCoord2f(GLfloat u, GLfloat v)
{
    if (gl_cur)
        gl_cur->cur_uv = (gl_vec2_t){u, v};
}

void glVertex2f(GLfloat x, GLfloat y) { glVertex3f(x, y, 0.0f); }

static void flush_imm(void)
{
    gl_context_t *c = gl_cur;
    if (!c || !c->imm_count)
        return;
    gl_mat4_t mv = c->mv_stack[c->mv_top];
    gl_mat4_t mvp = c->shadow_pass
                        ? gl_mat4_mul(c->shadow_vp, mv)
                        : gl_mat4_mul(c->proj_stack[c->proj_top], mv);
    unsigned n = c->imm_count;
    if (c->prim_mode == GL_TRIANGLES) {
        for (unsigned i = 0; i + 2 < n; i += 3)
            gl_submit_triangle(c, &c->imm[i], &c->imm[i + 1], &c->imm[i + 2], &mv, &mvp);
    } else if (c->prim_mode == GL_QUADS) {
        for (unsigned i = 0; i + 3 < n; i += 4) {
            gl_submit_triangle(c, &c->imm[i], &c->imm[i + 1], &c->imm[i + 2], &mv, &mvp);
            gl_submit_triangle(c, &c->imm[i], &c->imm[i + 2], &c->imm[i + 3], &mv, &mvp);
        }
    } else if (c->prim_mode == GL_TRIANGLE_FAN) {
        for (unsigned i = 1; i + 1 < n; i++)
            gl_submit_triangle(c, &c->imm[0], &c->imm[i], &c->imm[i + 1], &mv, &mvp);
    } else if (c->prim_mode == GL_TRIANGLE_STRIP) {
        for (unsigned i = 0; i + 2 < n; i++) {
            if (i & 1)
                gl_submit_triangle(c, &c->imm[i + 1], &c->imm[i], &c->imm[i + 2], &mv, &mvp);
            else
                gl_submit_triangle(c, &c->imm[i], &c->imm[i + 1], &c->imm[i + 2], &mv, &mvp);
        }
    } else if (c->prim_mode == GL_LINES) {
        for (unsigned i = 0; i + 1 < n; i += 2)
            gl_submit_line(c, &c->imm[i], &c->imm[i + 1], &mvp);
    } else if (c->prim_mode == GL_LINE_STRIP || c->prim_mode == GL_LINE_LOOP) {
        for (unsigned i = 0; i + 1 < n; i++)
            gl_submit_line(c, &c->imm[i], &c->imm[i + 1], &mvp);
        if (c->prim_mode == GL_LINE_LOOP && n >= 2)
            gl_submit_line(c, &c->imm[n - 1], &c->imm[0], &mvp);
    }
    c->imm_count = 0;
}

void glVertex3f(GLfloat x, GLfloat y, GLfloat z)
{
    gl_context_t *c = gl_cur;
    if (!c || !c->in_begin)
        return;
    gl_vertex_t *v = &c->imm[c->imm_count++];
    v->pos = gl_vec3(x, y, z);
    v->normal = c->cur_normal;
    v->uv = c->cur_uv;
    v->color = gl_pack_rgba(c->cur_color.x, c->cur_color.y, c->cur_color.z, c->cur_color.w);
    if (c->imm_count == GL_IMM_MAX) {
        if (c->prim_mode == GL_TRIANGLES || c->prim_mode == GL_QUADS ||
            c->prim_mode == GL_LINES) {
            flush_imm();
        } else if (c->prim_mode == GL_TRIANGLE_STRIP) {
            /* GL_IMM_MAX is even, so preserving the last 2 vertices preserves winding parity. */
            gl_vertex_t v1 = c->imm[GL_IMM_MAX - 2];
            gl_vertex_t v2 = c->imm[GL_IMM_MAX - 1];
            flush_imm();
            c->imm[0] = v1;
            c->imm[1] = v2;
            c->imm_count = 2;
        } else if (c->prim_mode == GL_TRIANGLE_FAN) {
            gl_vertex_t v0 = c->imm[0];
            gl_vertex_t vlast = c->imm[GL_IMM_MAX - 1];
            flush_imm();
            c->imm[0] = v0;
            c->imm[1] = vlast;
            c->imm_count = 2;
        } else if (c->prim_mode == GL_LINE_STRIP) {
            gl_vertex_t vlast = c->imm[GL_IMM_MAX - 1];
            flush_imm();
            c->imm[0] = vlast;
            c->imm_count = 1;
        } else {
            c->imm_count = GL_IMM_MAX - 1;
        }
    }
}

void glEnd(void)
{
    if (!gl_cur || !gl_cur->in_begin)
        return;
    flush_imm();
    gl_cur->in_begin = false;
}

void glDrawMesh(const gl_vertex_t *verts, unsigned vert_count,
                const uint16_t *indices, unsigned index_count)
{
    gl_context_t *c = gl_cur;
    if (!c || !verts || !indices || !vert_count || index_count < 3)
        return;
    gl_mat4_t mv = c->mv_stack[c->mv_top];
    gl_mat4_t mvp = c->shadow_pass
                        ? gl_mat4_mul(c->shadow_vp, mv)
                        : gl_mat4_mul(c->proj_stack[c->proj_top], mv);
    for (unsigned i = 0; i + 2 < index_count; i += 3) {
        unsigned i0 = indices[i], i1 = indices[i + 1], i2 = indices[i + 2];
        if (i0 < vert_count && i1 < vert_count && i2 < vert_count)
            gl_submit_triangle(c, &verts[i0], &verts[i1], &verts[i2], &mv, &mvp);
    }
}
