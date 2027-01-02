#ifndef CIEL_GL_H
#define CIEL_GL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int32_t  GLint;
typedef uint32_t GLuint;
typedef int32_t  GLsizei;
typedef float    GLfloat;
typedef uint32_t GLenum;
typedef uint32_t GLbitfield;
typedef uint8_t  GLboolean;
typedef uint8_t  GLubyte;

#define GL_FALSE 0
#define GL_TRUE  1

/* Clear buffer bits */
#define GL_COLOR_BUFFER_BIT 0x00004000u
#define GL_DEPTH_BUFFER_BIT 0x00000100u

/* Primitive modes */
#define GL_POINTS         0x0000u
#define GL_LINES          0x0001u
#define GL_LINE_LOOP      0x0002u
#define GL_LINE_STRIP     0x0003u
#define GL_TRIANGLES      0x0004u
#define GL_TRIANGLE_STRIP 0x0005u
#define GL_TRIANGLE_FAN   0x0006u
#define GL_QUADS          0x0007u

/* Matrix modes */
#define GL_MODELVIEW  0x1700u
#define GL_PROJECTION 0x1701u

/* Enable / disable capabilities */
#define GL_DEPTH_TEST 0x0B71u
#define GL_CULL_FACE  0x0B44u
#define GL_BLEND      0x0BE2u
#define GL_LIGHTING   0x0B50u
#define GL_TEXTURE_2D 0x0DE1u
#define GL_WIREFRAME  0x1B01u

/* Face culling / winding */
#define GL_FRONT 0x0404u
#define GL_BACK  0x0405u
#define GL_CW    0x0900u
#define GL_CCW   0x0901u

/* Blend factors */
#define GL_ZERO                0u
#define GL_ONE                 1u
#define GL_SRC_ALPHA           0x0302u
#define GL_ONE_MINUS_SRC_ALPHA 0x0303u

/* Context creation flags */
#define GL_CTX_DEPTH      (1u << 0)
#define GL_CTX_SHADOW_128 (1u << 1)
#define GL_CTX_SHADOW_256 (1u << 2)

/* Math types */
typedef struct { GLfloat x, y; } gl_vec2_t;
typedef struct { GLfloat x, y, z; } gl_vec3_t;
typedef struct { GLfloat x, y, z, w; } gl_vec4_t;
typedef struct { GLfloat m[16]; } gl_mat4_t;

/* Vertex structure for fast indexed mesh submission */
typedef struct {
    gl_vec3_t pos;
    gl_vec3_t normal;
    gl_vec2_t uv;
    uint32_t  color; /* 0xAARRGGBB */
} gl_vertex_t;

/* 2D texture */
typedef struct {
    unsigned width, height;
    const uint32_t *pixels; /* 0xAARRGGBB */
} gl_texture_t;

/* Fragment shader input (interpolated per pixel, perspective-correct) */
typedef struct {
    int x, y;
    GLfloat depth;       /* [0..1] */
    gl_vec3_t world_pos;
    gl_vec3_t normal;
    gl_vec2_t uv;
    gl_vec4_t color;     /* RGBA [0..1] */
    const void *uniforms;
} gl_frag_in_t;

typedef uint32_t (*gl_frag_shader_t)(const gl_frag_in_t *in);
typedef uint32_t (*gl_screen_shader_t)(int x, int y, int width, int height, const void *uniforms);
typedef uint32_t (*gl_skybox_shader_t)(gl_vec3_t dir, const void *uniforms);

typedef struct gl_context gl_context_t;

/* Context & presentation */
gl_context_t *glCreateContext(unsigned width, unsigned height, unsigned flags);
void          glDestroyContext(gl_context_t *ctx);
void          glMakeCurrent(gl_context_t *ctx);
gl_context_t *glGetCurrentContext(void);
int           glResizeContext(gl_context_t *ctx, unsigned width, unsigned height);
unsigned      glGetWidth(const gl_context_t *ctx);
unsigned      glGetHeight(const gl_context_t *ctx);
uint32_t     *glGetColorBuffer(gl_context_t *ctx);
uint16_t     *glGetDepthBuffer(gl_context_t *ctx);
int           glSwapBuffers(int gui_handle);
int           glSwapBuffersScaled(int gui_handle, unsigned dst_w, unsigned dst_h);
unsigned      glGetLastTriangles(const gl_context_t *ctx);
bool          glIsHardwareAccelerated(const gl_context_t *ctx);
const char   *glGetRendererString(const gl_context_t *ctx);
uint32_t      glGetTicksMs(void);
bool          glIsLowMemory(void);

/* State & clearing */
void glViewport(GLint x, GLint y, GLsizei width, GLsizei height);
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void glClear(GLbitfield mask);
void glEnable(GLenum cap);
void glDisable(GLenum cap);
void glCullFace(GLenum mode);
void glFrontFace(GLenum mode);
void glBlendFunc(GLenum sfactor, GLenum dfactor);
void glDepthMask(GLboolean flag);
void glBindTexture2D(const gl_texture_t *tex);
void glUseFragmentShader(gl_frag_shader_t shader, const void *uniforms);
void glSetLightDir(GLfloat x, GLfloat y, GLfloat z);
void glSetAmbient(GLfloat r, GLfloat g, GLfloat b);

/* Matrix stack */
void glMatrixMode(GLenum mode);
void glLoadIdentity(void);
void glPushMatrix(void);
void glPopMatrix(void);
void glLoadMatrixf(const GLfloat *m);
void glMultMatrixf(const GLfloat *m);
void glGetMatrixf(GLenum mode, GLfloat *out);
void glTranslatef(GLfloat x, GLfloat y, GLfloat z);
void glRotatef(GLfloat angle_deg, GLfloat x, GLfloat y, GLfloat z);
void glScalef(GLfloat x, GLfloat y, GLfloat z);
void glPerspective(GLfloat fovy_deg, GLfloat aspect, GLfloat znear, GLfloat zfar);
void glOrtho(GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat znear, GLfloat zfar);
void glLookAt(GLfloat ex, GLfloat ey, GLfloat ez,
              GLfloat cx, GLfloat cy, GLfloat cz,
              GLfloat ux, GLfloat uy, GLfloat uz);

/* Immediate mode */
void glBegin(GLenum mode);
void glEnd(void);
void glColor3f(GLfloat r, GLfloat g, GLfloat b);
void glColor4f(GLfloat r, GLfloat g, GLfloat b, GLfloat a);
void glColor4ub(GLubyte r, GLubyte g, GLubyte b, GLubyte a);
void glNormal3f(GLfloat x, GLfloat y, GLfloat z);
void glTexCoord2f(GLfloat u, GLfloat v);
void glVertex2f(GLfloat x, GLfloat y);
void glVertex3f(GLfloat x, GLfloat y, GLfloat z);

/* Fast indexed mesh drawing */
void glDrawMesh(const gl_vertex_t *verts, unsigned vert_count,
                const uint16_t *indices, unsigned index_count);

/* Shadow mapping */
void    glBeginShadowPass(const gl_mat4_t *light_vp);
void    glEndShadowPass(void);
GLfloat glSampleShadow(const gl_context_t *ctx, gl_vec3_t world_pos, GLfloat bias);

/* Skybox & fullscreen shaders */
void glDrawSkybox(gl_skybox_shader_t shader, const void *uniforms,
                  gl_vec3_t cam_right, gl_vec3_t cam_up, gl_vec3_t cam_fwd, GLfloat tan_half_fov);
void glRunFullscreenShader(gl_screen_shader_t shader, const void *uniforms, unsigned step);

/* Fast 2D / pixel-art / HUD overlay helpers */
void glDrawRect(int x, int y, int w, int h, uint32_t argb);
void glDrawRectBlend(int x, int y, int w, int h, uint32_t argb);
void glDrawLine2D(int x0, int y0, int x1, int y1, uint32_t argb);
void glDrawSprite(int x, int y, int scale, const uint32_t *pixels, int sw, int sh);
void glDrawText(int x, int y, const char *text, uint32_t argb, uint32_t bg_argb);

/* Fast accelerated math utilities */
GLfloat   gl_fast_sin(GLfloat rad);
GLfloat   gl_fast_cos(GLfloat rad);

static inline GLfloat gl_fast_inv_sqrt(GLfloat x)
{
    if (x <= 1e-20f)
        return 0.0f;
    union { GLfloat f; uint32_t i; } u = { .f = x };
    u.i = 0x5f3759dfu - (u.i >> 1);
    GLfloat y = u.f;
    return y * (1.5f - 0.5f * x * y * y);
}

static inline GLfloat gl_fast_sqrt(GLfloat x)
{
    return x <= 0.0f ? 0.0f : x * gl_fast_inv_sqrt(x);
}

static inline GLfloat gl_fast_atan2(GLfloat y, GLfloat x)
{
    const GLfloat pi = 3.14159265f;
    const GLfloat hpi = 1.57079632f;
    if (x == 0.0f)
        return y > 0.0f ? hpi : (y < 0.0f ? -hpi : 0.0f);
    GLfloat ax = x < 0.0f ? -x : x;
    GLfloat ay = y < 0.0f ? -y : y;
    GLfloat a, r;
    if (ax >= ay) {
        r = ay / ax;
        a = r * (0.97239411f - 0.19194795f * r * r);
    } else {
        r = ax / ay;
        a = hpi - r * (0.97239411f - 0.19194795f * r * r);
    }
    if (x < 0.0f) a = pi - a;
    if (y < 0.0f) a = -a;
    return a;
}

static inline void glFitResolution(unsigned win_w, unsigned win_h,
                                   unsigned max_w, unsigned max_h,
                                   unsigned *out_w, unsigned *out_h)
{
    if (!win_w) win_w = 1;
    if (!win_h) win_h = 1;
    unsigned rw = win_w, rh = win_h;
    if (rw > max_w) {
        rh = (rh * max_w + rw / 2u) / rw;
        rw = max_w;
    }
    if (rh > max_h) {
        rw = (rw * max_h + rh / 2u) / rh;
        rh = max_h;
    }
    if (rw > win_w) rw = win_w;
    if (rh > win_h) rh = win_h;
    if (rw < 64u) rw = win_w < 64u ? win_w : 64u;
    if (rh < 48u) rh = win_h < 48u ? win_h : 48u;
    *out_w = rw;
    *out_h = rh;
}

static inline gl_vec3_t gl_vec3(GLfloat x, GLfloat y, GLfloat z) { return (gl_vec3_t){x, y, z}; }
static inline gl_vec3_t gl_vec3_add(gl_vec3_t a, gl_vec3_t b) { return (gl_vec3_t){a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline gl_vec3_t gl_vec3_sub(gl_vec3_t a, gl_vec3_t b) { return (gl_vec3_t){a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline gl_vec3_t gl_vec3_scale(gl_vec3_t a, GLfloat s) { return (gl_vec3_t){a.x * s, a.y * s, a.z * s}; }
static inline GLfloat   gl_vec3_dot(gl_vec3_t a, gl_vec3_t b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

static inline gl_vec3_t gl_vec3_cross(gl_vec3_t a, gl_vec3_t b)
{
    return (gl_vec3_t){
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

static inline gl_vec3_t gl_vec3_norm(gl_vec3_t v)
{
    GLfloat l2 = v.x * v.x + v.y * v.y + v.z * v.z;
    if (l2 <= 1e-12f)
        return (gl_vec3_t){0.0f, 1.0f, 0.0f};
    GLfloat inv = gl_fast_inv_sqrt(l2);
    return (gl_vec3_t){v.x * inv, v.y * inv, v.z * inv};
}

static inline gl_vec3_t gl_vec3_reflect(gl_vec3_t i, gl_vec3_t n)
{
    GLfloat d = 2.0f * (i.x * n.x + i.y * n.y + i.z * n.z);
    return (gl_vec3_t){i.x - d * n.x, i.y - d * n.y, i.z - d * n.z};
}

static inline uint32_t gl_pack_rgba(GLfloat r, GLfloat g, GLfloat b, GLfloat a)
{
    int ri = (int)(r * 255.0f + 0.5f);
    int gi = (int)(g * 255.0f + 0.5f);
    int bi = (int)(b * 255.0f + 0.5f);
    int ai = (int)(a * 255.0f + 0.5f);
    if (ri < 0) ri = 0; else if (ri > 255) ri = 255;
    if (gi < 0) gi = 0; else if (gi > 255) gi = 255;
    if (bi < 0) bi = 0; else if (bi > 255) bi = 255;
    if (ai < 0) ai = 0; else if (ai > 255) ai = 255;
    return ((uint32_t)ai << 24) | ((uint32_t)ri << 16) | ((uint32_t)gi << 8) | (uint32_t)bi;
}

static inline uint32_t gl_blend_argb(uint32_t dst, uint32_t src)
{
    unsigned a = (src >> 24) & 255u;
    if (a == 0u) return dst;
    if (a == 255u) return src;
    unsigned inv = 255u - a;
    unsigned r = (((src >> 16) & 255u) * a + ((dst >> 16) & 255u) * inv) >> 8;
    unsigned g = (((src >> 8)  & 255u) * a + ((dst >> 8)  & 255u) * inv) >> 8;
    unsigned b = ((src & 255u) * a + (dst & 255u) * inv) >> 8;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static inline uint32_t gl_lerp_rgb(uint32_t a, uint32_t b, unsigned t256)
{
    unsigned inv = 256u - t256;
    unsigned r  = (((a >> 16) & 255u) * inv + ((b >> 16) & 255u) * t256) >> 8;
    unsigned g  = (((a >> 8)  & 255u) * inv + ((b >> 8)  & 255u) * t256) >> 8;
    unsigned bl = ((a & 255u) * inv + (b & 255u) * t256) >> 8;
    return 0xFF000000u | (r << 16) | (g << 8) | bl;
}

gl_mat4_t gl_mat4_identity(void);
gl_mat4_t gl_mat4_mul(gl_mat4_t a, gl_mat4_t b);
gl_vec4_t gl_mat4_mul_vec4(gl_mat4_t m, gl_vec4_t v);
gl_mat4_t gl_mat4_lookat(gl_vec3_t eye, gl_vec3_t center, gl_vec3_t up);
gl_mat4_t gl_mat4_ortho(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f);
gl_mat4_t gl_mat4_perspective(GLfloat fovy_deg, GLfloat aspect, GLfloat n, GLfloat f);
uint32_t  gl_sample_tex2d(const gl_texture_t *tex, GLfloat u, GLfloat v);

#ifdef __cplusplus
}
#endif

#endif
