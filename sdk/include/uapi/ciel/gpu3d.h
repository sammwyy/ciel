#ifndef CIEL_UAPI_GPU3D_H
#define CIEL_UAPI_GPU3D_H

#include <stdint.h>

/* Hardware 3D rasterizer ABI shared by VirGL 3D (QEMU) and SVGA3D (VMware/VirtualBox). */

#define CIEL_GPU3D_MAX_WIDTH    1024u
#define CIEL_GPU3D_MAX_HEIGHT   1024u
#define CIEL_GPU3D_MAX_PIXELS   (640u * 480u)
#define CIEL_GPU3D_MAX_VERTICES 4096u

enum {
    CIEL_GPU3D_F_CLEAR_COLOR  = 1u << 0,
    CIEL_GPU3D_F_CLEAR_DEPTH  = 1u << 1,
    CIEL_GPU3D_F_UPLOAD_COLOR = 1u << 2,
    CIEL_GPU3D_F_DEPTH_TEST   = 1u << 3,
    CIEL_GPU3D_F_DEPTH_WRITE  = 1u << 4,
    CIEL_GPU3D_F_CULL_BACK    = 1u << 5,
    CIEL_GPU3D_F_CULL_FRONT   = 1u << 6,
    CIEL_GPU3D_F_FRONT_CW     = 1u << 7,
    CIEL_GPU3D_F_BLEND        = 1u << 8,
    CIEL_GPU3D_F_WIREFRAME    = 1u << 9,
    CIEL_GPU3D_F_NO_READBACK  = 1u << 10,
};

/* IEEE-754 float bit patterns stored as uint32_t so Ring-0 drivers need no FPU/SSE. */
typedef struct {
    uint32_t x, y, z, w;      /* clip-space position (OpenGL NDC: z in [-w, w]) */
    uint32_t r, g, b, a;      /* linear RGBA [0..1] */
    uint32_t sx, sy, sz, rhw; /* screen-space POSITIONT (x, y, z in [0..1], 1/w) */
    uint32_t color;           /* packed 0xAARRGGBB (D3DCOLOR) */
    uint32_t _pad[3];
} ciel_gpu3d_vert_t;

typedef struct {
    uint32_t width, height;
    uint32_t clear_color;     /* 0xAARRGGBB */
    uint32_t clear_rgba[4];   /* IEEE-754 float r, g, b, a [0..1] */
    uint32_t vp_scale[3];     /* IEEE-754 float w/2, -h/2, 0.5 */
    uint32_t vp_trans[3];     /* IEEE-754 float w/2,  h/2, 0.5 */
    uint32_t flags;           /* CIEL_GPU3D_F_* */
    uint32_t vertex_count;    /* multiple of 3, <= CIEL_GPU3D_MAX_VERTICES */
    uint32_t vertices_addr;   /* user pointer to ciel_gpu3d_vert_t[vertex_count] */
    uint32_t pixels_addr;     /* user pointer to uint32_t[width * height] BGRA8888 */
} ciel_gpu3d_submit_t;

#endif /* CIEL_UAPI_GPU3D_H */
