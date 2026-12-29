/* Modern PCI VirtIO GPU. Only virtio-vga has a linear fallback after reset.
 * Small 2D updates can use a separate, bounded DMA staging area. */
#include "virtio_gpu.h"
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/gfx/dispi.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>

enum {
    CAP_COMMON = 1, CAP_NOTIFY = 2, CAP_ISR = 3, ACK = 1, DRIVER = 2, DRIVER_OK = 4, FEATURES_OK = 8,
    CREATE_2D = 0x101, SET_SCANOUT = 0x103, FLUSH = 0x104, TRANSFER = 0x105,
    ATTACH = 0x106, UPDATE_CURSOR = 0x300, MOVE_CURSOR = 0x301, OK_NODATA = 0x1100,
    CTX_CREATE = 0x200, CTX_ATTACH = 0x202, CREATE_3D = 0x204, SUBMIT_3D = 0x207,
    VIRGL = 1, CONTEXT = 1, SCRATCH = 3, COPY_REGION = (13 << 16) | 17,
    BLIT = (21 << 16) | 16, MASK_RGBA = 15,
    BGRA = 1, BGRX = 2, SCREEN = 1, CURSOR = 2, SIDE = 64,
    NEXT = 1, WRITE = 2, QUEUE_SIZE = 16, SPINS = 2000000, FENCE = 1
};

typedef struct {
    uint32_t device_select, device_features, driver_select, driver_features;
    uint16_t msix, num_queues;
    uint8_t status, generation;
    uint16_t select, size, vector, enable, notify_off;
    uint32_t desc, desc_hi, avail, avail_hi, used, used_hi;
} common_t;

typedef struct {
    uint64_t address;
    uint32_t length;
    uint16_t flags, next;
} descriptor_t;

typedef struct {
    uint32_t type, flags;
    uint64_t fence;
    uint32_t context, padding;
} header_t;

typedef struct { header_t header; rect_t r; uint32_t id, padding; } flush_t;

/* Eight independent descriptor pairs per queue, all in one DMA page. */
typedef struct {
    descriptor_t desc[QUEUE_SIZE];
    struct { uint16_t flags, index, ring[QUEUE_SIZE]; } avail;
    struct {
        uint16_t flags, index;
        struct { uint32_t id, length; } ring[QUEUE_SIZE];
    } used;
    struct {
        uint32_t request[36];
        header_t response;
    } slot[QUEUE_SIZE / 2];
} __attribute__((aligned(16))) ring_t;

typedef struct {
    ring_t *ring;
    volatile uint16_t *notify;
    uint16_t index, number;
    unsigned pending, staged;
    uint32_t started;
} queue_t;

_Static_assert(sizeof(common_t) == 56 && sizeof(header_t) == 24, "VirtIO wire layout");
_Static_assert(sizeof(ring_t) % 16 == 0 && 2 * sizeof(ring_t) <= PAGE_SIZE, "queue storage");

static volatile common_t *common;
static volatile uint8_t *notifications;
static uint32_t notify_length, multiplier;
static dma_buffer_t rings, sprite, staging;
static flush_t deferred;
static uint32_t gpu_staged, fence_id;
static volatile uint32_t gpu_irqs;
static volatile uint8_t *isr;
static bool interruptible;
static queue_t control, pointer;
static uint32_t gpu_frames, gpu_pixels, gpu_cursor_moves;
static uint32_t virgl_copies, virgl_scales;
static rect_t copied, scaled;
static display_scanout_t gpu;
static bool queue_failed;
static int cursor_x, cursor_y;
static bool cursor_ready, cursor_moved;

static void gpu_irq(void *context)
{
    UNUSED(context);
    /* Reading the ISR deasserts INTx. Only the BSP loop owns the rings. */
    if (isr && (*isr & 1))
        gpu_irqs++;
}

static bool capabilities(const pci_device_t *p)
{
    uint8_t bus = p->bus, slot = p->slot, fn = p->func;
    unsigned cap = pci_config_read8(bus, slot, fn, 0x34);
    common = NULL;
    notifications = NULL;
    isr = NULL;
    for (unsigned n = 0; n < 48 && cap >= 0x40 && !(cap & 3); n++) {
        uint32_t head = pci_config_read32(bus, slot, fn, cap);
        unsigned type = head >> 24, size = (head >> 16) & 255;
        if ((head & 255) == 9 && (type == CAP_COMMON || type == CAP_NOTIFY || type == CAP_ISR)) {
            if (size < (type == CAP_NOTIFY ? 20u : 16u) || size > 256 - cap)
                return false;
            unsigned bar = pci_config_read8(bus, slot, fn, cap + 4);
            uint32_t off = pci_config_read32(bus, slot, fn, cap + 8);
            uint32_t len = pci_config_read32(bus, slot, fn, cap + 12);
            if ((bar == 0 && !p->subclass) || (off & 3) || off > 65536 || len > 65536 - off ||
                len < (type == CAP_COMMON ? sizeof(common_t) : type == CAP_ISR ? 1u : 2u))
                return false;
            volatile uint8_t *base = pci_mmio(p, bar, off + len);
            if (!base)
                return false;
            if (type == CAP_COMMON)
                common = (volatile common_t *)(base + off);
            else if (type == CAP_ISR)
                isr = base + off;
            else {
                notifications = base + off;
                notify_length = len;
                multiplier = pci_config_read32(bus, slot, fn, cap + 16);
            }
        }
        cap = (head >> 8) & 255;
    }
    return !cap && common && notifications;
}

static bool reset(void)
{
    common->status = 0;
    for (unsigned i = 0; i < SPINS; i++) {
        if (!common->status)
            return true;
        __asm__ volatile("pause");
    }
    return false;
}

static void stop(void)
{
    if (!rings.virt)
        return;
    if (!reset())
        panic("VirtIO GPU reset failed with live DMA");
    cursor_ready = cursor_moved = false;
    gpu.copy = NULL;
    gpu.fill = NULL;
    gpu.snapshot = NULL;
    gpu.scale = NULL;
    copied = scaled = (rect_t){0};
    deferred.id = 0;
    dma_free(&staging);
    dma_free(&sprite);
    dma_free(&rings);
}

static bool setup_queue(queue_t *q, unsigned number)
{
    if (number >= common->num_queues)
        return false;
    common->select = number;
    if (common->enable || common->size < QUEUE_SIZE)
        return false;
    uint64_t off = (uint64_t)common->notify_off * multiplier;
    if ((off & 1) || off > notify_length - 2)
        return false;
    *q = (queue_t){ .ring = (ring_t *)rings.virt + number, .number = number,
                     .notify = (volatile uint16_t *)(notifications + (size_t)off) };
    ring_t *r = q->ring;
    r->avail.flags = 1; /* Poll completions without raising interrupts. */
    common->size = QUEUE_SIZE;
    common->desc = (uintptr_t)r->desc;
    common->desc_hi = 0;
    common->avail = (uintptr_t)&r->avail;
    common->avail_hi = 0;
    common->used = (uintptr_t)&r->used;
    common->used_hi = 0;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    common->enable = 1;
    return common->enable == 1;
}

static bool reap(queue_t *q, bool wait)
{
    ring_t *r = q->ring;
    if (queue_failed)
        return false;
    for (unsigned i = 0; q->pending; i++) {
        uint16_t used = __atomic_load_n(&r->used.index, __ATOMIC_ACQUIRE);
        if (used != q->index) {
            unsigned pos = q->index % QUEUE_SIZE;
            unsigned id = r->used.ring[pos].id, len = r->used.ring[pos].length;
            if ((uint16_t)(used - q->index) > QUEUE_SIZE / 2 || id >= QUEUE_SIZE ||
                (id & 1) || !(q->pending & (1u << id)))
                goto failed;
            q->pending &= ~(1u << id);
            q->index++;
            if (q == &control ? len != sizeof(header_t) ||
                r->slot[id / 2].response.type != OK_NODATA : len != 0)
                goto failed;
            if (q == &control && (r->slot[id / 2].request[1] & FENCE)) {
                const header_t *reply = &r->slot[id / 2].response;
                if (!(reply->flags & FENCE) || reply->fence != r->slot[id / 2].request[2])
                    goto failed;
            }
            continue;
        }
        if (!wait && (uint32_t)timer_ticks() - q->started < 250)
            return true;
        if (!wait || i >= SPINS)
            goto failed;
        __asm__ volatile("pause");
    }
    return true;
failed:
    klog("[vgpu] queue %u command failed or timed out\n", q->number);
    queue_failed = true;
    return false;
}

static bool kick(queue_t *q, bool wait)
{
    unsigned count = q->staged;
    q->staged = 0;
    q->started = timer_ticks();
    for (unsigned i = 0; i < count; i++)
        q->pending |= 1u << (2 * i);
    __atomic_store_n(&q->ring->avail.index, (uint16_t)(q->index + count), __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    *q->notify = q->number;
    scanout_stats.commands += count;
    scanout_stats.kicks++;
    return !wait || reap(q, true);
}

static bool stage(queue_t *q, const void *request, size_t bytes)
{
    ring_t *r = q->ring;
    if (!reap(q, true) || bytes > sizeof(r->slot[0].request) ||
        (q->staged == ARRAY_SIZE(r->slot) && !kick(q, true)))
        return false;
    unsigned n = q->staged++, id = n * 2;
    memcpy(r->slot[n].request, request, bytes);
    r->slot[n].response.type = 0;
    r->desc[id] = (descriptor_t){(uintptr_t)r->slot[n].request, bytes, q == &control ? NEXT : 0, id + 1};
    r->desc[id + 1] = (descriptor_t){(uintptr_t)&r->slot[n].response, sizeof(header_t), WRITE, 0};
    r->avail.ring[(q->index + n) % QUEUE_SIZE] = id;
    return true;
}

static bool submit(queue_t *q, const void *request, size_t bytes)
{
    return stage(q, request, bytes) && kick(q, true);
}

static bool finish_upload(bool wait)
{
    if (!reap(&control, wait))
        return false;
    if (!deferred.id || control.pending)
        return true;
    control.ring->avail.flags = 1;
    if (!stage(&control, &deferred, sizeof(deferred)) || !kick(&control, false))
        return false;
    deferred.id = 0;
    return true;
}

static bool poll(void)
{
    return !rings.virt || (finish_upload(false) && reap(&pointer, false));
}

static bool uploading(void)
{
    return deferred.id != 0;
}

/* Use native texture coordinates for both resources. Y_0_TOP would flip
 * transfers but not every host renderer's fast CopyImageSubData path. */
static bool texture(unsigned id, unsigned w, unsigned h)
{
    struct {
        header_t header;
        uint32_t id, target, format, bind, width, height, depth, layers;
        uint32_t last_level, samples, flags, padding;
    } cmd = { {.type = CREATE_3D}, id, 2, BGRX, 2, w, h, 1, 1, 0, 0, 0, 0 };
    return submit(&control, &cmd, sizeof(cmd));
}

static bool resource(unsigned id, unsigned format, unsigned w, unsigned h,
                     const void *pixels, bool virgl)
{
    struct { header_t header; uint32_t id, format, w, h; } create =
        { {.type = CREATE_2D}, id, format, w, h };
    struct {
        header_t header;
        uint32_t id, count;
        struct { uint64_t address; uint32_t length, padding; } entry[2];
    } attach = { {.type = ATTACH}, id, 1, {{(uintptr_t)pixels, w * h * 4, 0}} };
    if (id == SCREEN && staging.virt) {
        attach.count++;
        attach.entry[1].address = staging.phys;
        attach.entry[1].length = staging.size;
    }
    bool created = virgl ? texture(id, w, h) : submit(&control, &create, sizeof(create));
    return created && submit(&control, &attach, sizeof(attach) -
                             (2 - attach.count) * sizeof(attach.entry[0]));
}

static bool transfer(unsigned id, rect_t area, unsigned width)
{
    struct { header_t header; rect_t r; uint64_t offset; uint32_t id, padding; } cmd =
        { {.type = TRANSFER}, area, (area.y * width + area.x) * 4, id, 0 };
    return id == SCREEN ? stage(&control, &cmd, sizeof(cmd)) : submit(&control, &cmd, sizeof(cmd));
}

static rect_t cover(rect_t a, rect_t b)
{
    int x = MIN(a.x, b.x), y = MIN(a.y, b.y);
    return rect_make(x, y, MAX(a.x + a.w, b.x + b.w) - x, MAX(a.y + a.h, b.y + b.h) - y);
}

/* VirGL copies cannot overlap. Stage both blits in a single command
 * buffer through a host-only texture (no second guest framebuffer). */
static bool copy_region(rect_t dst, rect_t src)
{
    struct {
        header_t header;
        uint32_t bytes, padding;
        uint32_t save[14], restore[14];
    } cmd = {
        {.type = SUBMIT_3D, .context = CONTEXT}, 28 * sizeof(uint32_t), 0,
        {COPY_REGION, SCRATCH, 0, 0, 0, 0, SCREEN, 0, src.x, src.y, 0, src.w, src.h, 1},
        {COPY_REGION, SCREEN, 0, dst.x, dst.y, 0, SCRATCH, 0, 0, 0, 0, dst.w, dst.h, 1}
    };
    if (rect_empty(rect_intersect(src, dst))) {
        cmd.save[1] = SCREEN;
        cmd.save[3] = dst.x;
        cmd.save[4] = dst.y;
        cmd.bytes = sizeof(cmd.save);
    }
    if (!submit(&control, &cmd, sizeof(cmd) - sizeof(cmd.save) * 2 + cmd.bytes)) {
        gpu.copy = NULL;
        return false;
    }
    virgl_copies++;
    copied = copied.w ? cover(copied, dst) : dst;
    return true;
}

/* The grip owns SCRATCH for the duration of a clean, topmost resize.
 * Always resample the original, never the previous scaled result. */
static bool stage_snapshot(rect_t src)
{
    struct {
        header_t header;
        uint32_t bytes, padding, save[14];
    } cmd = {
        {.type = SUBMIT_3D, .context = CONTEXT}, 14 * sizeof(uint32_t), 0,
        {COPY_REGION, SCRATCH, 0, 0, 0, 0, SCREEN, 0, src.x, src.y, 0, src.w, src.h, 1}
    };
    return stage(&control, &cmd, sizeof(cmd));
}

static bool snapshot(rect_t src)
{
    return stage_snapshot(src) && kick(&control, true);
}

static bool blit(rect_t dst, rect_t src, rect_t keep)
{
    struct {
        header_t header;
        uint32_t bytes, padding, blit[22];
    } cmd = {
        {.type = SUBMIT_3D, .context = CONTEXT}, 22 * sizeof(uint32_t), 0,
        {BLIT, MASK_RGBA, 0, 0,
         SCREEN, 0, BGRX, dst.x, dst.y, 0, dst.w, dst.h, 1,
         SCRATCH, 0, BGRX, 0, 0, 0, src.w, src.h, 1}
    };
    if (!stage(&control, &cmd, sizeof(cmd)))
        return false;
    scaled = keep;
    return true;
}

static bool scale(rect_t dst, rect_t src, rect_t keep)
{
    if (!blit(dst, src, keep))
        return false;
    virgl_scales++;
    return true;
}

/* Outside a resize the existing scratch texture can hold a swatch. Queue
 * the upload, snapshot and nearest blit in order with the surrounding DMA.
 * Only skip the solid interior once all three commands have been staged. */
static bool fill(rect_t dst, unsigned stride)
{
    rect_t pixel = rect_make(dst.x, dst.y, 1, 1);
    if (!transfer(SCREEN, pixel, stride) || !stage_snapshot(pixel) || !blit(dst, pixel, dst))
        return false;
    scanout_stats.dma_pixels++;
    gpu_pixels++;
    return true;
}

static bool virgl_init(rect_t full)
{
    struct { header_t header; uint32_t length, init; char name[64]; } ctx =
        { {.type = CTX_CREATE, .context = CONTEXT}, 4, 0, "Ciel" };
    struct { header_t header; uint32_t id, padding; } attach =
        { {.type = CTX_ATTACH, .context = CONTEXT}, SCREEN, 0 };
    if (!submit(&control, &ctx, sizeof(ctx)) || !texture(SCRATCH, full.w, full.h) ||
        !submit(&control, &attach, sizeof(attach)))
        return false;
    attach.id = SCRATCH;
    return submit(&control, &attach, sizeof(attach));
}

static bool blank(const fb_info_t *fb, bool off)
{
    rect_t r = off ? (rect_t){0} : rect_make(0, 0, fb->width, fb->height);
    struct { header_t header; rect_t r; uint32_t output, id; } set =
        { {.type = SET_SCANOUT}, r, 0, off ? 0 : SCREEN };
    return finish_upload(true) && submit(&control, &set, sizeof(set));
}

static bool start(const fb_info_t *fb)
{
    if (!reset() || !dma_alloc(&rings, 2 * sizeof(ring_t)))
        return false;
    dma_zero(&rings);
    queue_failed = false;
    common->status = ACK;
    common->status = ACK | DRIVER;
    common->device_select = 1;
    if (!(common->device_features & 1)) /* VIRTIO_F_VERSION_1 */
        return false;
    common->device_select = 0;
    unsigned features = common->device_features & VIRGL;
    common->driver_select = 0;
    common->driver_features = features;
    common->driver_select = 1;
    common->driver_features = 1;
    common->status = ACK | DRIVER | FEATURES_OK;
    if (!(common->status & FEATURES_OK) || !setup_queue(&control, 0))
        return false;
    cursor_ready = setup_queue(&pointer, 1);
    common->status = ACK | DRIVER | FEATURES_OK | DRIVER_OK;
    if (!(features & VIRGL) && interruptible && pmm_free_bytes() >= 6 * 1024 * 1024 &&
        dma_alloc(&staging, 256 * 1024)) {
        dma_zero(&staging);
        klog("[vgpu] fenced 2D staging enabled (256 KiB)\n");
    }
    rect_t full = rect_make(0, 0, fb->width, fb->height);
    if (!resource(SCREEN, BGRX, full.w, full.h, fb->back, features & VIRGL) ||
        !blank(fb, false))
        return false;
    klog("[vgpu] 2D scanout %dx%d, shared back buffer\n", full.w, full.h);
    if ((features & VIRGL) && virgl_init(full)) {
        gpu.copy = copy_region;
        gpu.fill = fill;
        gpu.snapshot = snapshot;
        gpu.scale = scale;
        klog("[vgpu] VirGL 3D context ready for texture copies\n");
    }
    return true;
}

static bool cursor(int x, int y, cursor_pixel_fn pixel, unsigned w, unsigned h)
{
    if (!cursor_ready || w > SIDE || h > SIDE)
        return false;
    bool first = !sprite.virt;
    if (!pixel && first)
        return true;
    if (first) {
        if (!finish_upload(true))
            goto failed;
        if (!dma_alloc(&sprite, SIDE * SIDE * 4))
            goto failed;
        dma_zero(&sprite);
        for (unsigned row = 0; row < h; row++)
            for (unsigned col = 0; col < w; col++)
                ((uint32_t *)sprite.virt)[row * SIDE + col] = pixel(col, row);
        if (!resource(CURSOR, BGRA, SIDE, SIDE, sprite.virt, false) ||
            !transfer(CURSOR, rect_make(0, 0, SIDE, SIDE), SIDE))
            goto failed;
    } else if (x == cursor_x && y == cursor_y)
        return true;
    struct {
        header_t header;
        uint32_t output, x, y, reserved, id, hot_x, hot_y, padding;
    } cmd = { {.type = pixel && cursor_moved ? MOVE_CURSOR : UPDATE_CURSOR},
              0, pixel ? x : 0, pixel ? y : 0, 0, pixel ? CURSOR : 0, 0, 0, 0 };
    if (!stage(&pointer, &cmd, sizeof(cmd)) || !kick(&pointer, first))
        goto failed;
    if (first)
        klog("[vgpu] hardware cursor enabled\n");
    /* Reassert the shape once after switching to absolute input. */
    cursor_moved = pixel && !first;
    cursor_x = x;
    cursor_y = y;
    gpu_cursor_moves++;
    return true;
failed:
    cursor_ready = false;
    klog("[vgpu] using software cursor\n");
    return false;
}

/* The host advances by the full resource stride even on a narrow update.
 * Use the second scatter/gather entry only for short, dense damage. */
static bool upload_async(const fb_info_t *fb, flush_t flush)
{
    rect_t r = flush.r;
    unsigned stride = fb->width * sizeof(uint32_t);
    unsigned offset = fb->height * stride;
    for (int y = 0; y < r.h; y++)
        memcpy((uint8_t *)staging.virt + y * stride,
               fb->back + (r.y + y) * fb->width + r.x, r.w * sizeof(uint32_t));
    struct { header_t header; rect_t r; uint64_t offset; uint32_t id, padding; } cmd =
        { {.type = TRANSFER, .flags = FENCE, .fence = ++fence_id}, r, offset, SCREEN, 0 };
    if (!stage(&control, &cmd, sizeof(cmd)))
        return false;
    control.ring->avail.flags = 0;
    deferred = flush;
    gpu_staged++;
    return kick(&control, false);
}

static bool present(const fb_info_t *fb, const rect_t *areas, size_t count)
{
    if ((!rings.virt && !start(fb)) || !finish_upload(true))
        return false;
    /* Expose the finished frame once, not a succession of partial strips. */
    rect_t r = areas[0];
    unsigned pixels = r.w * r.h;
    for (size_t i = 1; i < count; i++) {
        rect_t b = areas[i];
        pixels += b.w * b.h;
        r = cover(r, b);
    }
    flush_t flush =
        { {.type = FLUSH}, copied.w ? cover(r, copied) : r, SCREEN, 0 };
    copied = (rect_t){0};
    /* Do not upload the space between an isolated clock and a window. */
    bool async = staging.virt && r.h * fb->width * sizeof(uint32_t) <= staging.size &&
                 (unsigned)(r.w * r.h) <= pixels + pixels / 4;
    if (async) {
        if (!upload_async(fb, flush))
            return false;
        pixels = r.w * r.h;
    } else if (scaled.w) {
        pixels = 0;
        for (size_t i = 0; i < count; i++) {
            rect_t parts[4];
            unsigned n = rect_subtract(areas[i], scaled, parts);
            for (unsigned j = 0; j < n; j++) {
                if (!transfer(SCREEN, parts[j], fb->width))
                    return false;
                pixels += parts[j].w * parts[j].h;
            }
        }
        scaled = (rect_t){0};
    } else if ((gpu.copy || count <= 8) && (unsigned)(r.w * r.h) > pixels + pixels / 4) {
        for (size_t i = 0; i < count; i++)
            if (!transfer(SCREEN, areas[i], fb->width))
                return false;
    } else {
        if (!transfer(SCREEN, r, fb->width))
            return false;
        pixels = r.w * r.h;
    }
    /* Direct DMA still owns the compositor buffer until the queue retires. */
    if (!async && (!kick(&control, true) || !stage(&control, &flush, sizeof(flush)) ||
                   !kick(&control, false)))
        return false;
    gpu_frames++;
    gpu_pixels += pixels;
    scanout_stats.dma_pixels += pixels;
    return true;
}

const display_scanout_t *virtio_gpu_probe(const pci_device_t *pci)
{
    static irq_listener_t listener = {.ack = gpu_irq};
    gpu = (display_scanout_t){.present = present, .cursor = cursor, .blank = blank, .stop = stop,
                              .poll = poll, .uploading = uploading};
    if (!capabilities(pci) || !pci_enable_bus_master(pci))
        return NULL;
    interruptible = isr && pci->irq_pin && !(pci->command & (1u << 10)) &&
                    irq_listen(pci->irq_line, &listener);
    return &gpu;
}

static bool standalone_probe(uintptr_t *address)
{
    *address = 0; /* No CPU-visible framebuffer. */
    return true;
}

static bool standalone_mode(uint16_t w, uint16_t h, uint16_t bpp)
{
    return bpp == 32 && w >= 640 && h >= 480 && w <= 4096 && h <= 4096;
}

static bool standalone_set(uint16_t w, uint16_t h, uint16_t bpp, unsigned *pitch)
{
    if (!standalone_mode(w, h, bpp))
        return false;
    *pitch = w * 4;
    return true;
}

static bool standalone_match(const kernel_device_t *device)
{
    const pci_device_t *p = device->bus_data;
    return p->vendor_id == 0x1af4 && p->device_id == 0x1050 &&
           p->class_code == 3 && (!p->subclass || p->subclass == 0x80);
}

static bool standalone_bind(kernel_device_t *device)
{
    static display_driver_t driver = {
        .name = "VirtIO GPU", .probe = standalone_probe, .supports = standalone_mode,
        .set_mode = standalone_set, .disable = stop
    };
    const pci_device_t *pci = device->bus_data;
    if (!pci->subclass)
        return dispi_attach(pci, virtio_gpu_probe, NULL);
    pci_device_t vga;
    if (driver.scanout || pci_find_class(3, 0, 0, &vga))
        return false;
    driver.scanout = virtio_gpu_probe(device->bus_data);
    if (!driver.scanout)
        return false;
    gfx_register_display(&driver);
    klog("[vgpu] standalone PCI display, no VGA aperture\n");
    return true;
}

static kernel_driver_t standalone = {
    .name = "virtio-gpu", .bus = DEVICE_BUS_PCI,
    .match = standalone_match, .probe = standalone_bind
};
DEVICE_MODULE(standalone, INIT_DRIVERS);
