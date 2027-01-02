/* SVGA II register-mode scanout with write tracking or a legacy FIFO. */
#include <arch/io.h>
#include <ciel/device/driver.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/memory.h>
#include "svga_fifo.h"

enum {
    ID = 0, ENABLE = 1, WIDTH = 2, HEIGHT = 3, MAX_WIDTH = 4, MAX_HEIGHT = 5,
    BPP = 7, PITCH = 12, OFFSET = 14, VRAM = 15, CAPS = 17, FIFO_BYTES = 19,
    CONFIG_DONE = 20, SYNC = 21, BUSY = 22, TRACES = 45,
    CURSOR_ID = 24, CURSOR_X = 25, CURSOR_Y = 26, CURSOR_ON = 27,
    CAP_FILL = 1, CAP_COPY = 2, CAP_CURSOR = 1 << 5, CAP_BYPASS_2 = 1 << 7,
    CAP_3D = 0x00004000, CAP_EXTENDED_FIFO = 0x00008000, CAP_TRACES = 0x00200000,
    FIFO_SIZE = 65536,
    S3D_CID = 1, S3D_SID_COLOR = 1, S3D_SID_DEPTH = 2, S3D_SID_VBO = 3,
    S3D_VBO_BYTES = CIEL_GPU3D_MAX_VERTICES * 32u,
    S3D_RT_MAX_BYTES = CIEL_GPU3D_MAX_PIXELS * 4u,
    S3D_SCRATCH_BYTES = S3D_RT_MAX_BYTES + S3D_VBO_BYTES
};

static uint16_t io;
static uintptr_t base;
static unsigned max_width, max_height, memory;
static volatile uint32_t *fifo, *mode_fifo;
static bool online, retry_full;
static bool cursor_capable, cursor_defined, cursor_moved;
static int cursor_x, cursor_y;
static unsigned accel_caps;
static uint32_t svga_copies, svga_fills;
static display_driver_t driver;
static bool s3d_capable, s3d_ready, s3d_failed, extended_updates;
static uint32_t s3d_scratch_off, s3d_rt_w, s3d_rt_h, s3d_fence;
static const gpu3d_driver_t svga3d_driver;

static bool accel(rect_t dst, const rect_t *src, color_t color);
static void svga3d_reset_state(void);

static void write_reg(unsigned reg, unsigned value)
{
    outl(io, reg);
    outl(io + 1, value);
}

static unsigned read_reg(unsigned reg)
{
    outl(io, reg);
    return inl(io + 1);
}

static bool probe(uintptr_t *address)
{
    *address = base;
    return base != 0;
}

static bool supports(uint16_t width, uint16_t height, uint16_t bpp)
{
    /* The legacy FIFO implementation (including QEMU) only accepts 32. */
    return width <= max_width && height <= max_height &&
           (bpp == 32 || (bpp == 16 && !fifo)) &&
           ALIGN_UP(width * (bpp / 8u), 4u) * height <= memory;
}

static void disable(void)
{
    svga3d_reset_state();
    if (cursor_defined) {
        write_reg(CURSOR_ON, 0);
        cursor_defined = cursor_moved = false;
    }
    if ((fifo || mode_fifo) && online)
        write_reg(CONFIG_DONE, 0);
    write_reg(ENABLE, 0);
    online = false;
    driver.accel = NULL;
}

static bool cursor(int x, int y, cursor_pixel_fn pixel, unsigned w, unsigned h)
{
    if (!online || !cursor_capable || w > 32 || h > 32)
        return false;
    if (!pixel) {
        write_reg(CURSOR_ON, 0);
        cursor_x = cursor_y = -1;
        return true;
    }
    if (cursor_defined && x == cursor_x && y == cursor_y)
        return true;
    /* The frontend can replace the initial sprite when the USB tablet
     * becomes active. Publish it again on the first actual motion. */
    if (!cursor_moved) {
        /* DEFINE_CURSOR: DWORD-aligned monochrome AND and XOR planes,
         * most significant bit first within each byte. */
        const uint32_t header[] = {19, 1, 0, 0, 32, h, 1, 1};
        unsigned pos = fifo[FIFO_NEXT];
        if (!svga_fifo_room(fifo, FIFO_SIZE, pos, ARRAY_SIZE(header) + 2 * h))
            return false;
        pos = svga_emit(fifo, FIFO_SIZE, pos, header, ARRAY_SIZE(header));
        for (unsigned plane = 0; plane < 2; plane++)
            for (unsigned row = 0; row < h; row++) {
                uint32_t bits = plane ? 0 : UINT32_MAX;
                for (unsigned col = 0; col < w; col++) {
                    uint32_t c = pixel(col, row);
                    if (plane ? (c & 128) : (c >> 24))
                        bits ^= 1u << (col ^ 7);
                }
                pos = svga_emit(fifo, FIFO_SIZE, pos, &bits, 1);
            }
        svga_publish(fifo, pos);
        write_reg(SYNC, 1);
        unsigned tries = 10000;
        while (tries && (read_reg(BUSY) || fifo[FIFO_STOP] != fifo[FIFO_NEXT]))
            tries--;
        if (!tries) {
            cursor_capable = false;
            return false;
        }
        write_reg(CURSOR_ID, 1);
        cursor_moved = cursor_defined;
        if (!cursor_defined)
            klog("[svga] hardware cursor enabled\n");
        cursor_defined = true;
    }
    cursor_x = x;
    cursor_y = y;
    write_reg(CURSOR_X, x);
    write_reg(CURSOR_Y, y);
    write_reg(CURSOR_ON, 1);
    return true;
}

static void svga3d_reset_state(void)
{
    gfx_unregister_gpu3d(&svga3d_driver);
    s3d_ready = false;
    s3d_rt_w = s3d_rt_h = 0;
    s3d_scratch_off = 0;
}

static bool svga3d_sync(void)
{
    if (!mode_fifo)
        return false;
    uint32_t seq = ++s3d_fence;
    uint32_t fence_cmd[2] = { SVGA_CMD_FENCE, seq };
    if (mode_fifo[FIFO_CAPABILITIES] & 1u) /* SVGA_FIFO_CAP_FENCE */
        svga_fifo_cmd(mode_fifo, PAGE_SIZE, FIFO_SIZE, fence_cmd, 2u);
    write_reg(SYNC, 1);
    for (unsigned i = 0; i < 400000u; i++) {
        if (!read_reg(BUSY) && mode_fifo[FIFO_STOP] == mode_fifo[FIFO_NEXT])
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

static bool svga3d_emit(const uint32_t *words, unsigned count)
{
    if (svga_fifo_cmd(mode_fifo, PAGE_SIZE, FIFO_SIZE, words, count))
        return true;
    if (!svga3d_sync())
        return false;
    return svga_fifo_cmd(mode_fifo, PAGE_SIZE, FIFO_SIZE, words, count);
}

static void svga3d_try_enable(uint16_t height, unsigned pitch)
{
    if (!s3d_capable || !mode_fifo || s3d_failed)
        return;
    uint32_t hwver = (mode_fifo[FIFO_CAPABILITIES] & (1u << 7))
        ? mode_fifo[FIFO_3D_HWVERSION_REVISED]
        : mode_fifo[FIFO_3D_HWVERSION];
    if (!hwver)
        hwver = mode_fifo[FIFO_3D_HWVERSION] ? mode_fifo[FIFO_3D_HWVERSION]
                                             : mode_fifo[FIFO_3D_HWVERSION_REVISED];
    if (hwver < 0x00020000u) {
        klog("[svga] 3D hwversion 0x%08x (< 2.0), using software 3D\n", hwver);
        return;
    }
    uint32_t fb_end = ALIGN_UP((uint32_t)height * pitch, PAGE_SIZE);
    if (memory <= fb_end || memory - fb_end < S3D_SCRATCH_BYTES) {
        klog("[svga] insufficient spare VRAM for SVGA3D scratch, using software 3D\n");
        return;
    }
    s3d_scratch_off = ALIGN_DOWN(memory - S3D_SCRATCH_BYTES, PAGE_SIZE);
    gfx_register_gpu3d(&svga3d_driver);
    klog("[svga] SVGA3D hardware rasterizer ready (hwver %u.%u, scratch +%u KiB)\n",
         hwver >> 16, hwver & 0xffu, s3d_scratch_off / 1024u);
}

static bool svga3d_ensure_ctx(void)
{
    if (s3d_ready)
        return true;
    uint32_t ctx[3] = { SVGA_3D_CMD_CONTEXT_DEFINE, 4u, S3D_CID };
    uint32_t vbo[14];
    unsigned vn = svga3d_pack_surface_define(
        vbo, S3D_SID_VBO,
        SVGA3D_SURF_HINT_VERTEXBUFFER | SVGA3D_SURF_HINT_DYNAMIC,
        SVGA3D_FMT_BUFFER, S3D_VBO_BYTES, 1u);
    if (!svga3d_emit(ctx, 3u) || !svga3d_emit(vbo, vn) || !svga3d_sync())
        return false;
    s3d_ready = true;
    return true;
}

static bool svga3d_ensure_rt(uint32_t w, uint32_t h)
{
    if (s3d_rt_w == w && s3d_rt_h == h)
        return true;
    if (s3d_rt_w) {
        uint32_t d1[3] = { SVGA_3D_CMD_SURFACE_DESTROY, 4u, S3D_SID_COLOR };
        uint32_t d2[3] = { SVGA_3D_CMD_SURFACE_DESTROY, 4u, S3D_SID_DEPTH };
        if (!svga3d_emit(d1, 3u) || !svga3d_emit(d2, 3u))
            return false;
        s3d_rt_w = s3d_rt_h = 0;
    }
    uint32_t c[14], z[14];
    unsigned cn = svga3d_pack_surface_define(
        c, S3D_SID_COLOR,
        SVGA3D_SURF_HINT_RENDERTARGET | SVGA3D_SURF_HINT_TEXTURE,
        SVGA3D_FMT_A8R8G8B8, w, h);
    unsigned zn = svga3d_pack_surface_define(
        z, S3D_SID_DEPTH,
        SVGA3D_SURF_HINT_DEPTHSTENCIL,
        SVGA3D_FMT_Z_D24S8, w, h);
    if (!svga3d_emit(c, cn) || !svga3d_emit(z, zn))
        return false;
    s3d_rt_w = w;
    s3d_rt_h = h;
    return true;
}

static bool svga3d_submit(const ciel_gpu3d_submit_t *req,
                          const ciel_gpu3d_vert_t *verts,
                          uint32_t *pixels)
{
    if (!online || !mode_fifo || !s3d_scratch_off || s3d_failed)
        return false;
    if (!svga3d_ensure_ctx() || !svga3d_ensure_rt(req->width, req->height))
        goto fail;

    uint32_t rt_off  = s3d_scratch_off;
    uint32_t vbo_off = s3d_scratch_off + S3D_RT_MAX_BYTES;
    size_t px_bytes  = (size_t)req->width * req->height * sizeof(uint32_t);

    if (req->flags & CIEL_GPU3D_F_UPLOAD_COLOR) {
        volatile uint32_t *dst = (volatile uint32_t *)(base + rt_off);
        for (size_t i = 0; i < px_bytes / 4u; i++)
            dst[i] = pixels[i];
        __atomic_thread_fence(__ATOMIC_RELEASE);
        uint32_t dma[21];
        unsigned dn = svga3d_pack_surface_dma(
            dma, S3D_SID_COLOR, rt_off, req->width * 4u,
            (uint32_t)px_bytes, SVGA3D_WRITE_HOST_VRAM, req->width, req->height);
        if (!svga3d_emit(dma, dn))
            goto fail;
    }

    if (req->vertex_count) {
        volatile uint32_t *vdst = (volatile uint32_t *)(base + vbo_off);
        for (uint32_t i = 0; i < req->vertex_count; i++) {
            vdst[i * 8u + 0u] = verts[i].x;
            vdst[i * 8u + 1u] = verts[i].y;
            vdst[i * 8u + 2u] = verts[i].z;
            vdst[i * 8u + 3u] = verts[i].w;
            vdst[i * 8u + 4u] = verts[i].r;
            vdst[i * 8u + 5u] = verts[i].g;
            vdst[i * 8u + 6u] = verts[i].b;
            vdst[i * 8u + 7u] = verts[i].a;
        }
        __atomic_thread_fence(__ATOMIC_RELEASE);
        uint32_t vbytes = req->vertex_count * 32u;
        uint32_t dma[21];
        unsigned dn = svga3d_pack_surface_dma(
            dma, S3D_SID_VBO, vbo_off, vbytes,
            vbytes, SVGA3D_WRITE_HOST_VRAM, vbytes, 1u);
        if (!svga3d_emit(dma, dn))
            goto fail;
    }

    uint32_t rt_c[7] = { SVGA_3D_CMD_SETRENDERTARGET, 20u, S3D_CID, SVGA3D_RT_COLOR0, S3D_SID_COLOR, 0u, 0u };
    uint32_t rt_z[7] = { SVGA_3D_CMD_SETRENDERTARGET, 20u, S3D_CID, SVGA3D_RT_DEPTH,  S3D_SID_DEPTH, 0u, 0u };
    uint32_t vp[7]   = { SVGA_3D_CMD_SETVIEWPORT, 20u, S3D_CID, 0u, 0u, req->width, req->height };
    uint32_t zr[5]   = { SVGA_3D_CMD_SETZRANGE, 12u, S3D_CID, 0x00000000u, 0x3f800000u };
    static const uint32_t xf_world[20] = {
        SVGA_3D_CMD_SETTRANSFORM, 72u, S3D_CID, SVGA3D_TRANSFORM_WORLD,
        0x3f800000u, 0u, 0u, 0u,
        0u, 0x3f800000u, 0u, 0u,
        0u, 0u, 0x3f800000u, 0u,
        0u, 0u, 0u, 0x3f800000u,
    };
    static const uint32_t xf_view[20] = {
        SVGA_3D_CMD_SETTRANSFORM, 72u, S3D_CID, SVGA3D_TRANSFORM_VIEW,
        0x3f800000u, 0u, 0u, 0u,
        0u, 0x3f800000u, 0u, 0u,
        0u, 0u, 0x3f800000u, 0u,
        0u, 0u, 0u, 0x3f800000u,
    };
    /* Map OpenGL clip-space z in [-w, +w] to D3D9/SVGA3D [0, +w]. */
    static const uint32_t xf_proj[20] = {
        SVGA_3D_CMD_SETTRANSFORM, 72u, S3D_CID, SVGA3D_TRANSFORM_PROJECTION,
        0x3f800000u, 0u, 0u, 0u,
        0u, 0x3f800000u, 0u, 0u,
        0u, 0u, 0x3f000000u, 0u,
        0u, 0u, 0x3f000000u, 0x3f800000u,
    };
    if (!svga3d_emit(rt_c, 7u) || !svga3d_emit(rt_z, 7u) ||
        !svga3d_emit(vp, 7u) || !svga3d_emit(zr, 5u) ||
        !svga3d_emit(xf_world, 20u) || !svga3d_emit(xf_view, 20u) ||
        !svga3d_emit(xf_proj, 20u))
        goto fail;

    uint32_t cflag = 0;
    if (req->flags & CIEL_GPU3D_F_CLEAR_COLOR) cflag |= SVGA3D_CLEAR_COLOR;
    if (req->flags & CIEL_GPU3D_F_CLEAR_DEPTH) cflag |= SVGA3D_CLEAR_DEPTH;
    if (cflag) {
        uint32_t clr[11] = {
            SVGA_3D_CMD_CLEAR, 36u, S3D_CID, cflag, req->clear_color, 0x3f800000u, 0u,
            0u, 0u, req->width, req->height
        };
        if (!svga3d_emit(clr, 11u))
            goto fail;
    }

    if (req->vertex_count) {
        uint32_t cull = 1u; /* NONE */
        if ((req->flags & CIEL_GPU3D_F_CULL_BACK) && (req->flags & CIEL_GPU3D_F_CULL_FRONT))
            cull = 4u; /* FRONT_BACK */
        else if (req->flags & CIEL_GPU3D_F_CULL_BACK)
            cull = 3u; /* BACK */
        else if (req->flags & CIEL_GPU3D_F_CULL_FRONT)
            cull = 2u; /* FRONT */
        uint32_t fill = ((req->flags & CIEL_GPU3D_F_WIREFRAME) ? 2u : 3u) | (4u << 16);
        uint32_t wind = (req->flags & CIEL_GPU3D_F_FRONT_CW) ? 1u : 2u;
        uint32_t rs[3 + 14 * 2] = {
            SVGA_3D_CMD_SETRENDERSTATE, 4u + 14u * 8u, S3D_CID,
            SVGA3D_RS_ZENABLE,          (req->flags & CIEL_GPU3D_F_DEPTH_TEST) ? 1u : 0u,
            SVGA3D_RS_ZWRITEENABLE,     (req->flags & CIEL_GPU3D_F_DEPTH_WRITE) ? 1u : 0u,
            SVGA3D_RS_ZFUNC,            4u, /* LESSEQUAL */
            SVGA3D_RS_LIGHTINGENABLE,   0u,
            SVGA3D_RS_SHADEMODE,        2u, /* SMOOTH */
            SVGA3D_RS_FILLMODE,         fill,
            SVGA3D_RS_FRONTWINDING,     wind,
            SVGA3D_RS_CULLMODE,         cull,
            SVGA3D_RS_BLENDENABLE,      (req->flags & CIEL_GPU3D_F_BLEND) ? 1u : 0u,
            SVGA3D_RS_SRCBLEND,         5u, /* SRCALPHA */
            SVGA3D_RS_DSTBLEND,         6u, /* INVSRCALPHA */
            SVGA3D_RS_BLENDEQUATION,    1u, /* ADD */
            SVGA3D_RS_COLORWRITEENABLE, 0xfu,
            SVGA3D_RS_CLIPPING,         1u,
        };
        uint32_t draw[30];
        unsigned dn = svga3d_pack_draw_clip(draw, S3D_CID, S3D_SID_VBO, req->vertex_count);
        if (!svga3d_emit(rs, ARRAY_SIZE(rs)) || !svga3d_emit(draw, dn))
            goto fail;
    }

    if (!(req->flags & CIEL_GPU3D_F_NO_READBACK)) {
        uint32_t rdma[21];
        unsigned rn = svga3d_pack_surface_dma(
            rdma, S3D_SID_COLOR, rt_off, req->width * 4u,
            (uint32_t)px_bytes, SVGA3D_READ_HOST_VRAM, req->width, req->height);
        if (!svga3d_emit(rdma, rn) || !svga3d_sync())
            goto fail;

        const volatile uint32_t *src = (const volatile uint32_t *)(base + rt_off);
        for (size_t i = 0; i < px_bytes / 4u; i++)
            pixels[i] = src[i];
    } else if (!svga3d_sync()) {
        goto fail;
    }
    return true;
fail:
    s3d_failed = true;
    svga3d_reset_state();
    klog("[svga] SVGA3D command timeout/error, falling back to software 3D\n");
    return false;
}

static uint32_t svga3d_vram_used_kib(void)
{
    uint32_t bytes = s3d_scratch_off ? S3D_SCRATCH_BYTES : 0u;
    if (s3d_rt_w && s3d_rt_h)
        bytes += s3d_rt_w * s3d_rt_h * 8u; /* color + depth surfaces */
    return (bytes + 1023u) / 1024u;
}

static const gpu3d_driver_t svga3d_driver = {
    .name = "SVGA3D",
    .submit = svga3d_submit,
    .vram_used_kib = svga3d_vram_used_kib,
};

static bool set_mode(uint16_t width, uint16_t height, uint16_t bpp, unsigned *pitch)
{
    if (!supports(width, height, bpp))
        return false;
    disable();
    write_reg(WIDTH, width);
    write_reg(HEIGHT, height);
    write_reg(BPP, bpp);
    write_reg(ENABLE, 1);
    *pitch = read_reg(PITCH);
    if (!(read_reg(ENABLE) & 1) || read_reg(WIDTH) != width ||
        read_reg(HEIGHT) != height || read_reg(BPP) != bpp || read_reg(OFFSET) ||
        *pitch < width * (bpp / 8u) || *pitch > memory / height ||
        *pitch % (bpp / 8u))
        return false;
    if (fifo) {
        fifo[FIFO_MIN] = fifo[FIFO_NEXT] = fifo[FIFO_STOP] = FIFO_HEADER_BYTES;
        fifo[FIFO_MAX] = FIFO_SIZE;
        retry_full = false;
        __atomic_thread_fence(__ATOMIC_RELEASE);
        write_reg(CONFIG_DONE, 1);
    } else {
        if (!extended_updates)
            write_reg(TRACES, 1);
        /* VMSVGA/VBoxSVGA applies register changes on the FIFO thread. Kick an
         * empty queue, leaving the extended register area untouched. */
        if (mode_fifo) {
            mode_fifo[FIFO_MIN] = mode_fifo[FIFO_NEXT] = mode_fifo[FIFO_STOP] = PAGE_SIZE;
            mode_fifo[FIFO_MAX] = FIFO_SIZE;
            retry_full = false;
            __atomic_thread_fence(__ATOMIC_RELEASE);
            write_reg(CONFIG_DONE, 1);
            write_reg(SYNC, 1);
        }
    }
    online = true;
    if (accel_caps)
        driver.accel = accel;
    if (s3d_capable && bpp == 32)
        svga3d_try_enable(height, *pitch);
    return true;
}

static void update(const rect_t *areas, size_t count)
{
    if (!online)
        return;
    /* The pixels are already in VRAM. If the ring is congested, notify
     * the device with one full refresh instead of dropping some rectangles. */
    if (fifo) {
        if (retry_full || !svga_fifo_updates(fifo, FIFO_SIZE, areas, count)) {
            rect_t full = rect_make(0, 0, gfx_width(), gfx_height());
            retry_full = !svga_fifo_updates(fifo, FIFO_SIZE, &full, 1);
        }
        write_reg(SYNC, 1);
    } else if (extended_updates && mode_fifo) {
        bool ok = !retry_full;
        for (size_t i = 0; ok && i < count; i++) {
            const uint32_t words[5] = {1u, areas[i].x, areas[i].y, areas[i].w, areas[i].h};
            ok = svga_fifo_cmd(mode_fifo, PAGE_SIZE, FIFO_SIZE, words, 5u);
        }
        if (!ok) {
            const uint32_t full[5] = {1u, 0u, 0u, gfx_width(), gfx_height()};
            retry_full = !svga_fifo_cmd(mode_fifo, PAGE_SIZE, FIFO_SIZE, full, 5u);
        }
        write_reg(SYNC, 1);
    }
}

static bool adopt(const boot_framebuffer_t *mode)
{
    /* Only take over matching linear 32-bit modes when 2D or 3D acceleration
     * is available. Disabling SVGA returns to the firmware VGA mode. */
    if ((!accel_caps && !s3d_capable) || mode->bpp != 32 ||
        mode->pitch != mode->width * 4 || !supports(mode->width, mode->height, 32))
        return false;
    unsigned pitch;
    if (set_mode(mode->width, mode->height, 32, &pitch) && pitch == mode->pitch)
        return true;
    disable();
    return false;
}

static bool accel(rect_t dst, const rect_t *src, color_t color)
{
    if (!online || !(accel_caps & (src ? CAP_COPY : CAP_FILL)) ||
        !svga_fifo_rect(fifo, FIFO_SIZE, dst, src, color))
        return false;
    /* Never let an asynchronous blit race subsequent CPU writes. */
    write_reg(SYNC, 1);
    for (unsigned i = 0; i < 10000; i++) {
        if (!read_reg(BUSY) && fifo[FIFO_STOP] == fifo[FIFO_NEXT]) {
            if (src)
                svga_copies++;
            else
                svga_fills++;
            return true;
        }
    }
    write_reg(CONFIG_DONE, 0);
    fifo[FIFO_NEXT] = fifo[FIFO_STOP] = FIFO_HEADER_BYTES;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    write_reg(CONFIG_DONE, 1);
    accel_caps = 0;
    driver.accel = NULL;
    retry_full = true;
    klog("[svga] blit timeout, reverting to CPU uploads\n");
    return false;
}

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *pci = dev->bus_data;
    if (pci->class_code != 3 || pci->subclass != 0)
        return false;
    return (pci->vendor_id == 0x15ad && pci->device_id == 0x0405) ||
           (pci->vendor_id == 0x80ee && pci->device_id == 0xbeef);
}

static bool bind(kernel_device_t *dev)
{
    if (base)
        return false;
    const pci_device_t *pci = dev->bus_data;
    bool vbox_svga = pci->vendor_id == 0x80ee && pci->device_id == 0xbeef;
    driver = (display_driver_t){
        .name = vbox_svga ? "VBoxSVGA" : "SVGA II", .virtual_modes = true,
        .probe = probe, .supports = supports, .set_mode = set_mode,
        .disable = disable, .update = update, .adopt = adopt, .cursor = cursor
    };
    unsigned vram_bar = 1;
    io = pci_io_bar(pci, 0, 16);
    if (!io && vbox_svga) {
        /* VirtualBox 6.1+ VBoxSVGA keeps VRAM on BAR0 (DISPI compatible)
         * and puts the SVGA II register ports on BAR1. */
        io = pci_io_bar(pci, 1, 16);
        vram_bar = 0;
    }
    if (!io)
        goto fail;
    write_reg(ID, 0x90000002);
    if (read_reg(ID) != 0x90000002)
        goto fail;
    unsigned caps = read_reg(CAPS);
    bool has_3d = (caps & CAP_3D) && (caps & CAP_EXTENDED_FIFO);
    if (vbox_svga && !has_3d)
        goto fail; /* Leave 2D-only VBoxSVGA on DISPI/VBVA */
    max_width = read_reg(MAX_WIDTH);
    max_height = read_reg(MAX_HEIGHT);
    unsigned vram = read_reg(VRAM);
    if (vram < 2 * 1024 * 1024 || vram == UINT32_MAX)
        goto fail;
    /* Traces cover the first 16 MiB. Keep the extra ULM mapping page
     * inside VRAM even for a manually selected display mode. */
    memory = MIN(vram - PAGE_SIZE, 16u * 1024 * 1024);
    if (!(caps & CAP_TRACES)) {
        if (read_reg(FIFO_BYTES) < FIFO_SIZE)
            goto fail;
        if (caps & CAP_EXTENDED_FIFO) {
            if (!has_3d)
                goto fail;
            mode_fifo = pci_mmio(pci, 2, FIFO_SIZE);
            if (!mode_fifo)
                goto fail;
            s3d_capable = true;
            extended_updates = true;
        } else {
            fifo = pci_mmio(pci, 2, FIFO_SIZE);
            if (!fifo)
                goto fail;
            accel_caps = caps & (CAP_COPY | CAP_FILL);
            cursor_capable = (caps & CAP_CURSOR) && (caps & CAP_BYPASS_2);
        }
    } else if (read_reg(FIFO_BYTES) >= FIFO_SIZE) {
        bool need_fifo = has_3d;
        if (!need_fifo) {
            for (size_t i = 0; i < device_count(); i++) {
                kernel_device_t *device = device_at(i);
                const pci_device_t *p = device->bus_data;
                if (device->bus == DEVICE_BUS_PCI && p->vendor_id == 0x80ee && p->device_id == 0xcafe) {
                    need_fifo = true;
                    break;
                }
            }
        }
        if (need_fifo) {
            mode_fifo = pci_mmio(pci, 2, FIFO_SIZE);
            if (!mode_fifo)
                goto fail;
            if (has_3d)
                s3d_capable = true;
        }
    }
    base = (uintptr_t)pci_mmio(pci, vram_bar, memory);
    if (!base)
        goto fail;
    driver.vram_kib = vram / 1024u;
    klog("[svga] %s %ux%u maximum, %u KiB VRAM, %s%s\n",
         driver.name, max_width, max_height, vram / 1024,
         fifo ? "FIFO" : (extended_updates ? "extended FIFO" : "traces"),
         s3d_capable ? ", SVGA3D capable" : "");
    if (accel_caps)
        klog("[svga] legacy 2D:%s%s\n", accel_caps & CAP_COPY ? " copy" : "",
             accel_caps & CAP_FILL ? " fill" : "");
    gfx_register_display(&driver);
    return true;
fail:
    io = 0;
    base = 0;
    fifo = NULL;
    mode_fifo = NULL;
    accel_caps = 0;
    cursor_capable = false;
    s3d_capable = false;
    extended_updates = false;
    return false;
}

static kernel_driver_t svga_driver = {
    .name = "svga-ii", .bus = DEVICE_BUS_PCI, .match = match, .probe = bind
};
DEVICE_MODULE(svga_driver, INIT_DRIVERS);
