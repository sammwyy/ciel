#include "internal.h"
#include <ciel/api.h>
#include <stdlib.h>
#include <string.h>

gl_context_t *gl_cur = NULL;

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
    gl_cur = ctx;
    return ctx;
}

void glDestroyContext(gl_context_t *ctx)
{
    if (!ctx)
        return;
    if (gl_cur == ctx)
        gl_cur = NULL;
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
uint32_t *glGetColorBuffer(gl_context_t *ctx) { return ctx ? ctx->color : NULL; }
uint16_t *glGetDepthBuffer(gl_context_t *ctx) { return ctx ? ctx->depth : NULL; }
unsigned glGetLastTriangles(const gl_context_t *ctx) { return ctx ? ctx->last_triangles : 0; }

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
    gl_cur->last_triangles = gl_cur->frame_triangles;
    gl_cur->frame_triangles = 0;
    return upload_context_tiles(gl_cur, gui_handle, CIEL_FRAME_COMMIT);
}

int glSwapBuffersScaled(int gui_handle, unsigned dst_w, unsigned dst_h)
{
    if (!gl_cur || !gl_cur->color || !gl_cur->tile_buf || gui_handle < 0 || !dst_w || !dst_h)
        return -1;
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

void glCullFace(GLenum mode) { if (gl_cur) gl_cur->cull_mode = mode; }
void glFrontFace(GLenum mode) { if (gl_cur) gl_cur->front_face = mode; }
void glBlendFunc(GLenum s, GLenum d) { if (gl_cur) { gl_cur->blend_src = s; gl_cur->blend_dst = d; } }
void glDepthMask(GLboolean flag) { if (gl_cur) gl_cur->depth_write = (flag != 0); }
void glBindTexture2D(const gl_texture_t *tex) { if (gl_cur) gl_cur->bound_tex = tex; }

void glUseFragmentShader(gl_frag_shader_t shader, const void *uniforms)
{
    if (!gl_cur) return;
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
        if (c->prim_mode == GL_TRIANGLES && (c->imm_count % 3) == 0)
            flush_imm();
        else if (c->prim_mode == GL_QUADS && (c->imm_count % 4) == 0)
            flush_imm();
        else if (c->prim_mode == GL_LINES && (c->imm_count % 2) == 0)
            flush_imm();
        else
            c->imm_count = GL_IMM_MAX - 1;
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
