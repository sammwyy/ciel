#ifndef CIEL_SVGA_FIFO_H
#define CIEL_SVGA_FIFO_H

#include <ciel/gfx/graphics.h>

enum {
    FIFO_MIN = 0, FIFO_MAX = 1, FIFO_NEXT = 2, FIFO_STOP = 3,
    FIFO_CAPABILITIES = 4, FIFO_FLAGS = 5, FIFO_FENCE = 6,
    FIFO_3D_HWVERSION = 7, FIFO_3D_HWVERSION_REVISED = 17,
    FIFO_HEADER_BYTES = 16,
    SVGA_CMD_FENCE = 30,
    SVGA_GMR_FRAMEBUFFER = 0xfffffffeu
};

/* Offsets are in bytes. Reserve the whole batch and leave one word free
 * so the consumer can distinguish full from empty. */
static inline bool svga_fifo_room_min(volatile uint32_t *fifo, unsigned min_off,
                                      unsigned size, unsigned pos, size_t words)
{
    unsigned stop = fifo[FIFO_STOP];
    if (pos < min_off || pos >= size || stop < min_off ||
        stop >= size || ((pos | stop | size | min_off) & 3))
        return false;
    unsigned room = stop > pos ? stop - pos : (size - pos) + (stop - min_off);
    return words < room / 4;
}

static inline unsigned svga_emit_min(volatile uint32_t *fifo, unsigned min_off,
                                     unsigned size, unsigned pos,
                                     const uint32_t *words, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        fifo[pos / 4] = words[i];
        pos = pos + 4 == size ? min_off : pos + 4;
    }
    return pos;
}

static inline bool svga_fifo_room(volatile uint32_t *fifo, unsigned size, unsigned pos, size_t words)
{
    return svga_fifo_room_min(fifo, FIFO_HEADER_BYTES, size, pos, words);
}

static inline unsigned svga_emit(volatile uint32_t *fifo, unsigned size, unsigned pos,
                                 const uint32_t *words, unsigned count)
{
    return svga_emit_min(fifo, FIFO_HEADER_BYTES, size, pos, words, count);
}

static inline void svga_publish(volatile uint32_t *fifo, unsigned pos)
{
    __atomic_thread_fence(__ATOMIC_RELEASE);
    fifo[FIFO_NEXT] = pos;
}

static inline bool svga_fifo_updates(volatile uint32_t *fifo, unsigned size,
                                     const rect_t *areas, size_t count)
{
    unsigned pos = fifo[FIFO_NEXT];
    if (count > size / 20 || !svga_fifo_room(fifo, size, pos, count * 5))
        return false;
    for (size_t i = 0; i < count; i++) {
        rect_t r = areas[i];
        const uint32_t words[] = {1, r.x, r.y, r.w, r.h};
        pos = svga_emit(fifo, size, pos, words, ARRAY_SIZE(words));
    }
    svga_publish(fifo, pos);
    return true;
}

static inline bool svga_fifo_rect(volatile uint32_t *fifo, unsigned size, rect_t dst,
                                  const rect_t *src, color_t color)
{
    const uint32_t fill[] = {2, color, dst.x, dst.y, dst.w, dst.h};
    const uint32_t copy[] = {3, src ? src->x : 0, src ? src->y : 0, dst.x, dst.y, dst.w, dst.h};
    unsigned n = src ? ARRAY_SIZE(copy) : ARRAY_SIZE(fill);
    unsigned pos = fifo[FIFO_NEXT];
    if (!svga_fifo_room(fifo, size, pos, n))
        return false;
    svga_publish(fifo, svga_emit(fifo, size, pos, src ? copy : fill, n));
    return true;
}

static inline bool svga_fifo_cmd(volatile uint32_t *fifo, unsigned min_off, unsigned size,
                                 const uint32_t *words, unsigned count)
{
    unsigned pos = fifo[FIFO_NEXT];
    if (!svga_fifo_room_min(fifo, min_off, size, pos, count))
        return false;
    svga_publish(fifo, svga_emit_min(fifo, min_off, size, pos, words, count));
    return true;
}

/* SVGA3D v2.0 wire constants (VMware SVGA II & VirtualBox VMSVGA/VBoxSVGA). */
enum {
    SVGA_3D_CMD_SURFACE_DEFINE    = 1040,
    SVGA_3D_CMD_SURFACE_DESTROY   = 1041,
    SVGA_3D_CMD_SURFACE_DMA       = 1044,
    SVGA_3D_CMD_CONTEXT_DEFINE    = 1045,
    SVGA_3D_CMD_CONTEXT_DESTROY   = 1046,
    SVGA_3D_CMD_SETTRANSFORM      = 1047,
    SVGA_3D_CMD_SETZRANGE         = 1048,
    SVGA_3D_CMD_SETRENDERSTATE    = 1049,
    SVGA_3D_CMD_SETRENDERTARGET   = 1050,
    SVGA_3D_CMD_SETVIEWPORT       = 1055,
    SVGA_3D_CMD_CLEAR             = 1057,
    SVGA_3D_CMD_DRAW_PRIMITIVES   = 1063,

    SVGA3D_TRANSFORM_WORLD        = 1,
    SVGA3D_TRANSFORM_VIEW         = 2,
    SVGA3D_TRANSFORM_PROJECTION   = 3,

    SVGA3D_FMT_A8R8G8B8           = 2,
    SVGA3D_FMT_Z_D16              = 8,
    SVGA3D_FMT_Z_D24S8            = 9,
    SVGA3D_FMT_BUFFER             = 37,
    SVGA3D_FMT_Z_D24X8            = 38,

    SVGA3D_SURF_HINT_DYNAMIC      = 1u << 2,
    SVGA3D_SURF_HINT_VERTEXBUFFER = 1u << 4,
    SVGA3D_SURF_HINT_TEXTURE      = 1u << 5,
    SVGA3D_SURF_HINT_RENDERTARGET = 1u << 6,
    SVGA3D_SURF_HINT_DEPTHSTENCIL = 1u << 7,

    SVGA3D_WRITE_HOST_VRAM        = 1,
    SVGA3D_READ_HOST_VRAM         = 2,
    SVGA3D_RT_DEPTH               = 0,
    SVGA3D_RT_COLOR0              = 2,
    SVGA3D_CLEAR_COLOR            = 1,
    SVGA3D_CLEAR_DEPTH            = 2,
    SVGA3D_PRIM_TRIANGLELIST      = 1,
    SVGA3D_DECLTYPE_FLOAT4        = 3,
    SVGA3D_DECLTYPE_D3DCOLOR      = 4,
    SVGA3D_DECLUSAGE_POSITION     = 0,
    SVGA3D_DECLUSAGE_POSITIONT    = 9,
    SVGA3D_DECLUSAGE_COLOR        = 10,

    SVGA3D_RS_ZENABLE             = 1,
    SVGA3D_RS_ZWRITEENABLE        = 2,
    SVGA3D_RS_BLENDENABLE         = 5,
    SVGA3D_RS_LIGHTINGENABLE      = 9,
    SVGA3D_RS_FILLMODE            = 29,
    SVGA3D_RS_SHADEMODE           = 30,
    SVGA3D_RS_SRCBLEND            = 32,
    SVGA3D_RS_DSTBLEND            = 33,
    SVGA3D_RS_BLENDEQUATION       = 34,
    SVGA3D_RS_CULLMODE            = 35,
    SVGA3D_RS_ZFUNC               = 36,
    SVGA3D_RS_FRONTWINDING        = 43,
    SVGA3D_RS_COLORWRITEENABLE    = 47,
    SVGA3D_RS_CLIPPING            = 68,
};

static inline unsigned svga3d_pack_surface_define(uint32_t *out, uint32_t sid,
                                                  uint32_t flags, uint32_t format,
                                                  uint32_t w, uint32_t h)
{
    out[0] = SVGA_3D_CMD_SURFACE_DEFINE;
    out[1] = 12u * 4u;
    out[2] = sid;
    out[3] = flags;
    out[4] = format;
    out[5] = 1u; /* face[0].numMipLevels */
    out[6] = 0u; out[7] = 0u; out[8] = 0u; out[9] = 0u; out[10] = 0u;
    out[11] = w;
    out[12] = h;
    out[13] = 1u;
    return 14u;
}

static inline unsigned svga3d_pack_surface_dma(uint32_t *out, uint32_t sid,
                                               uint32_t fb_offset, uint32_t pitch,
                                               uint32_t max_offset, uint32_t transfer,
                                               uint32_t w, uint32_t h)
{
    out[0] = SVGA_3D_CMD_SURFACE_DMA;
    out[1] = 19u * 4u;
    /* SVGAGuestImage */
    out[2] = SVGA_GMR_FRAMEBUFFER;
    out[3] = fb_offset;
    out[4] = pitch;
    /* SVGA3dSurfaceImageId */
    out[5] = sid;
    out[6] = 0u;
    out[7] = 0u;
    /* SVGA3dTransferType */
    out[8] = transfer;
    /* SVGA3dCopyBox */
    out[9]  = 0u; out[10] = 0u; out[11] = 0u;
    out[12] = w;  out[13] = h;  out[14] = 1u;
    out[15] = 0u; out[16] = 0u; out[17] = 0u;
    /* SVGA3dCmdSurfaceDMASuffix */
    out[18] = 12u;
    out[19] = max_offset;
    out[20] = 0u;
    return 21u;
}

static inline unsigned svga3d_pack_draw_clip(uint32_t *out, uint32_t cid,
                                             uint32_t vbo_sid, uint32_t vertex_count)
{
    out[0] = SVGA_3D_CMD_DRAW_PRIMITIVES;
    out[1] = 28u * 4u;
    out[2] = cid;
    out[3] = 2u; /* numVertexDecls */
    out[4] = 1u; /* numRanges */
    /* Decl 0: clip-space POSITION (FLOAT4 @ offset 0, stride 32) */
    out[5]  = SVGA3D_DECLTYPE_FLOAT4;
    out[6]  = 0u;
    out[7]  = SVGA3D_DECLUSAGE_POSITION;
    out[8]  = 0u;
    out[9]  = vbo_sid;
    out[10] = 0u;
    out[11] = 32u;
    out[12] = 0u;
    out[13] = vertex_count;
    /* Decl 1: RGBA COLOR (FLOAT4 @ offset 16, stride 32) */
    out[14] = SVGA3D_DECLTYPE_FLOAT4;
    out[15] = 0u;
    out[16] = SVGA3D_DECLUSAGE_COLOR;
    out[17] = 0u;
    out[18] = vbo_sid;
    out[19] = 16u;
    out[20] = 32u;
    out[21] = 0u;
    out[22] = vertex_count;
    /* Range 0: non-indexed TRIANGLELIST */
    out[23] = SVGA3D_PRIM_TRIANGLELIST;
    out[24] = vertex_count / 3u;
    out[25] = 0xffffffffu; /* SVGA3D_INVALID_ID */
    out[26] = 0u;
    out[27] = 0u;
    out[28] = 0u;
    out[29] = 0u;
    return 30u;
}

#endif
