#include "internal.h"
#include <math.h>
#include <string.h>

#define GL_PI 3.14159265358979323846f
#define GL_TWO_PI 6.28318530717958647692f
#define GL_DEG2RAD (GL_PI / 180.0f)
#define TRIG_BITS 10
#define TRIG_SIZE (1u << TRIG_BITS)
#define TRIG_MASK (TRIG_SIZE - 1u)

static GLfloat sin_lut[TRIG_SIZE + 1];
static bool trig_ready;

static inline int fast_floor_i(GLfloat x)
{
    int i = (int)x;
    return (x < (GLfloat)i) ? (i - 1) : i;
}

static void ensure_trig(void)
{
    if (trig_ready)
        return;
    for (unsigned i = 0; i <= TRIG_SIZE; i++)
        sin_lut[i] = (GLfloat)sin((double)i * ((double)GL_TWO_PI / (double)TRIG_SIZE));
    trig_ready = true;
}

GLfloat gl_fast_sin(GLfloat rad)
{
    ensure_trig();
    GLfloat idx = rad * ((GLfloat)TRIG_SIZE / GL_TWO_PI);
    int i0 = fast_floor_i(idx);
    GLfloat frac = idx - (GLfloat)i0;
    unsigned k = (unsigned)i0 & TRIG_MASK;
    return sin_lut[k] + (sin_lut[k + 1] - sin_lut[k]) * frac;
}

GLfloat gl_fast_cos(GLfloat rad)
{
    return gl_fast_sin(rad + (GL_PI * 0.5f));
}

/* Column-major 4x4 matrices (OpenGL convention: m[col * 4 + row]) */
gl_mat4_t gl_mat4_identity(void)
{
    gl_mat4_t r;
    memset(&r, 0, sizeof(r));
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

gl_mat4_t gl_mat4_mul(gl_mat4_t a, gl_mat4_t b)
{
    gl_mat4_t r;
    for (int col = 0; col < 4; col++) {
        for (int row = 0; row < 4; row++) {
            r.m[col * 4 + row] =
                a.m[0 * 4 + row] * b.m[col * 4 + 0] +
                a.m[1 * 4 + row] * b.m[col * 4 + 1] +
                a.m[2 * 4 + row] * b.m[col * 4 + 2] +
                a.m[3 * 4 + row] * b.m[col * 4 + 3];
        }
    }
    return r;
}

gl_vec4_t gl_mat4_mul_vec4(gl_mat4_t m, gl_vec4_t v)
{
    return (gl_vec4_t){
        m.m[0] * v.x + m.m[4] * v.y + m.m[8]  * v.z + m.m[12] * v.w,
        m.m[1] * v.x + m.m[5] * v.y + m.m[9]  * v.z + m.m[13] * v.w,
        m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z + m.m[14] * v.w,
        m.m[3] * v.x + m.m[7] * v.y + m.m[11] * v.z + m.m[15] * v.w
    };
}

gl_mat4_t gl_mat4_perspective(GLfloat fovy_deg, GLfloat aspect, GLfloat n, GLfloat f)
{
    gl_mat4_t r;
    memset(&r, 0, sizeof(r));
    GLfloat half = fovy_deg * 0.5f * GL_DEG2RAD;
    GLfloat s = gl_fast_sin(half);
    GLfloat c = gl_fast_cos(half);
    GLfloat cot = (s > 1e-6f || s < -1e-6f) ? (c / s) : 1.0f;
    r.m[0] = cot / (aspect > 1e-5f ? aspect : 1.0f);
    r.m[5] = cot;
    r.m[10] = -(f + n) / (f - n);
    r.m[11] = -1.0f;
    r.m[14] = -(2.0f * f * n) / (f - n);
    return r;
}

gl_mat4_t gl_mat4_ortho(GLfloat l, GLfloat r, GLfloat b, GLfloat t, GLfloat n, GLfloat f)
{
    gl_mat4_t m = gl_mat4_identity();
    m.m[0]  = 2.0f / (r - l);
    m.m[5]  = 2.0f / (t - b);
    m.m[10] = -2.0f / (f - n);
    m.m[12] = -(r + l) / (r - l);
    m.m[13] = -(t + b) / (t - b);
    m.m[14] = -(f + n) / (f - n);
    return m;
}

gl_mat4_t gl_mat4_lookat(gl_vec3_t eye, gl_vec3_t center, gl_vec3_t up)
{
    gl_vec3_t f = gl_vec3_norm(gl_vec3_sub(center, eye));
    gl_vec3_t s = gl_vec3_norm(gl_vec3_cross(f, up));
    gl_vec3_t u = gl_vec3_cross(s, f);
    gl_mat4_t m = gl_mat4_identity();
    m.m[0] = s.x;  m.m[4] = s.y;  m.m[8]  = s.z;
    m.m[1] = u.x;  m.m[5] = u.y;  m.m[9]  = u.z;
    m.m[2] = -f.x; m.m[6] = -f.y; m.m[10] = -f.z;
    m.m[12] = -gl_vec3_dot(s, eye);
    m.m[13] = -gl_vec3_dot(u, eye);
    m.m[14] =  gl_vec3_dot(f, eye);
    return m;
}

static gl_mat4_t *active_mat(void)
{
    if (!gl_cur)
        return NULL;
    return gl_cur->matrix_mode == GL_PROJECTION
               ? &gl_cur->proj_stack[gl_cur->proj_top]
               : &gl_cur->mv_stack[gl_cur->mv_top];
}

void glMatrixMode(GLenum mode)
{
    if (gl_cur && (mode == GL_MODELVIEW || mode == GL_PROJECTION))
        gl_cur->matrix_mode = mode;
}

void glLoadIdentity(void)
{
    gl_mat4_t *m = active_mat();
    if (m)
        *m = gl_mat4_identity();
}

void glPushMatrix(void)
{
    if (!gl_cur)
        return;
    if (gl_cur->matrix_mode == GL_PROJECTION) {
        if (gl_cur->proj_top + 1 < GL_STACK_MAX) {
            gl_cur->proj_stack[gl_cur->proj_top + 1] = gl_cur->proj_stack[gl_cur->proj_top];
            gl_cur->proj_top++;
        }
    } else if (gl_cur->mv_top + 1 < GL_STACK_MAX) {
        gl_cur->mv_stack[gl_cur->mv_top + 1] = gl_cur->mv_stack[gl_cur->mv_top];
        gl_cur->mv_top++;
    }
}

void glPopMatrix(void)
{
    if (!gl_cur)
        return;
    if (gl_cur->matrix_mode == GL_PROJECTION) {
        if (gl_cur->proj_top > 0)
            gl_cur->proj_top--;
    } else if (gl_cur->mv_top > 0) {
        gl_cur->mv_top--;
    }
}

void glLoadMatrixf(const GLfloat *src)
{
    gl_mat4_t *m = active_mat();
    if (m && src)
        memcpy(m->m, src, sizeof(m->m));
}

void glMultMatrixf(const GLfloat *src)
{
    gl_mat4_t *m = active_mat();
    if (!m || !src)
        return;
    gl_mat4_t rhs;
    memcpy(rhs.m, src, sizeof(rhs.m));
    *m = gl_mat4_mul(*m, rhs);
}

void glGetMatrixf(GLenum mode, GLfloat *out)
{
    if (!gl_cur || !out)
        return;
    const gl_mat4_t *m = (mode == GL_PROJECTION)
                             ? &gl_cur->proj_stack[gl_cur->proj_top]
                             : &gl_cur->mv_stack[gl_cur->mv_top];
    memcpy(out, m->m, sizeof(m->m));
}

void glTranslatef(GLfloat x, GLfloat y, GLfloat z)
{
    gl_mat4_t *m = active_mat();
    if (!m)
        return;
    gl_mat4_t t = gl_mat4_identity();
    t.m[12] = x;
    t.m[13] = y;
    t.m[14] = z;
    *m = gl_mat4_mul(*m, t);
}

void glScalef(GLfloat x, GLfloat y, GLfloat z)
{
    gl_mat4_t *m = active_mat();
    if (!m)
        return;
    gl_mat4_t s = gl_mat4_identity();
    s.m[0] = x;
    s.m[5] = y;
    s.m[10] = z;
    *m = gl_mat4_mul(*m, s);
}

void glRotatef(GLfloat angle_deg, GLfloat x, GLfloat y, GLfloat z)
{
    gl_mat4_t *m = active_mat();
    if (!m)
        return;
    gl_vec3_t a = gl_vec3_norm(gl_vec3(x, y, z));
    GLfloat rad = angle_deg * GL_DEG2RAD;
    GLfloat s = gl_fast_sin(rad);
    GLfloat c = gl_fast_cos(rad);
    GLfloat omc = 1.0f - c;
    gl_mat4_t r = gl_mat4_identity();
    r.m[0]  = a.x * a.x * omc + c;
    r.m[1]  = a.y * a.x * omc + a.z * s;
    r.m[2]  = a.z * a.x * omc - a.y * s;
    r.m[4]  = a.x * a.y * omc - a.z * s;
    r.m[5]  = a.y * a.y * omc + c;
    r.m[6]  = a.z * a.y * omc + a.x * s;
    r.m[8]  = a.x * a.z * omc + a.y * s;
    r.m[9]  = a.y * a.z * omc - a.x * s;
    r.m[10] = a.z * a.z * omc + c;
    *m = gl_mat4_mul(*m, r);
}

void glPerspective(GLfloat fovy_deg, GLfloat aspect, GLfloat znear, GLfloat zfar)
{
    gl_mat4_t *m = active_mat();
    if (m)
        *m = gl_mat4_mul(*m, gl_mat4_perspective(fovy_deg, aspect, znear, zfar));
}

void glOrtho(GLfloat left, GLfloat right, GLfloat bottom, GLfloat top, GLfloat znear, GLfloat zfar)
{
    gl_mat4_t *m = active_mat();
    if (m)
        *m = gl_mat4_mul(*m, gl_mat4_ortho(left, right, bottom, top, znear, zfar));
}

void glLookAt(GLfloat ex, GLfloat ey, GLfloat ez,
              GLfloat cx, GLfloat cy, GLfloat cz,
              GLfloat ux, GLfloat uy, GLfloat uz)
{
    gl_mat4_t *m = active_mat();
    if (m)
        *m = gl_mat4_mul(*m, gl_mat4_lookat(gl_vec3(ex, ey, ez),
                                            gl_vec3(cx, cy, cz),
                                            gl_vec3(ux, uy, uz)));
}

uint32_t gl_sample_tex2d(const gl_texture_t *tex, GLfloat u, GLfloat v)
{
    if (!tex || !tex->pixels || !tex->width || !tex->height)
        return 0xFFFFFFFFu;
    u -= (GLfloat)fast_floor_i(u);
    v -= (GLfloat)fast_floor_i(v);
    unsigned tx = (unsigned)(u * (GLfloat)tex->width);
    unsigned ty = (unsigned)(v * (GLfloat)tex->height);
    if (tx >= tex->width) tx = tex->width - 1;
    if (ty >= tex->height) ty = tex->height - 1;
    return tex->pixels[ty * tex->width + tx];
}
