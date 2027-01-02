#ifndef CIEL_LIBGL_INTERNAL_H
#define CIEL_LIBGL_INTERNAL_H

#include <GL/gl.h>
#include <ciel/gpu3d.h>

#define GL_STACK_MAX 16
#define GL_IMM_MAX   96
#define GL_HW_BATCH_MAX 3072u
#define GL_HW_BATCH_MIN 512u

typedef struct {
    gl_vec4_t clip;
    gl_vec3_t world;
    gl_vec3_t normal;
    gl_vec2_t uv;
    gl_vec4_t color;
} gl_xvert_t;

struct gl_context {
    unsigned width, height;
    unsigned flags;
    uint32_t *color;
    uint16_t *depth;
    uint32_t *tile_buf;
    int configured_handle;
    unsigned configured_w, configured_h;

    /* Shadow map */
    unsigned shadow_size;
    uint16_t *shadow_depth;
    gl_mat4_t shadow_vp;
    bool shadow_pass;
    bool has_shadow_map;

    /* Viewport */
    int vp_x, vp_y, vp_w, vp_h;

    /* Clear & state */
    uint32_t clear_color;
    bool depth_test;
    bool depth_write;
    bool cull_face;
    bool blend;
    bool lighting;
    bool texture_2d;
    bool wireframe;
    GLenum cull_mode;
    GLenum front_face;
    GLenum blend_src;
    GLenum blend_dst;

    /* Lighting & shaders */
    gl_vec3_t light_dir;
    gl_vec3_t ambient;
    const gl_texture_t *bound_tex;
    gl_frag_shader_t frag_shader;
    const void *frag_uniforms;

    /* Matrix stacks */
    GLenum matrix_mode;
    gl_mat4_t mv_stack[GL_STACK_MAX];
    gl_mat4_t proj_stack[GL_STACK_MAX];
    int mv_top;
    int proj_top;

    /* Immediate mode buffer */
    bool in_begin;
    GLenum prim_mode;
    gl_vec4_t cur_color;
    gl_vec3_t cur_normal;
    gl_vec2_t cur_uv;
    gl_vertex_t imm[GL_IMM_MAX];
    unsigned imm_count;

    /* Hardware 3D batcher */
    bool hw_accel;
    char hw_renderer[24];
    ciel_gpu3d_vert_t *hw_verts;
    unsigned hw_cap;
    unsigned hw_count;
    uint32_t hw_state_flags;
    bool hw_clear_color;
    bool hw_clear_depth;
    bool hw_need_upload;
    bool hw_dirty_rt;

    /* Stats */
    unsigned last_triangles;
    unsigned frame_triangles;
};

extern gl_context_t *gl_cur;

void gl_hw_flush_ex(gl_context_t *ctx, bool readback);
void gl_hw_flush(gl_context_t *ctx);
void gl_hw_mark_cpu_write(gl_context_t *ctx);
uint32_t gl_hw_current_flags(const gl_context_t *ctx);
bool gl_hw_can_raster(const gl_context_t *ctx);
void gl_submit_triangle(gl_context_t *ctx, const gl_vertex_t *a,
                        const gl_vertex_t *b, const gl_vertex_t *c,
                        const gl_mat4_t *mv, const gl_mat4_t *mvp);
void gl_submit_line(gl_context_t *ctx, const gl_vertex_t *a,
                    const gl_vertex_t *b, const gl_mat4_t *mvp);

#endif
