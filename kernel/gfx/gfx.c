/* Framebuffer graphics engine.
 *
 * Everything is drawn into a back buffer held in ordinary system memory and
 * copied to the adapter once per frame.  A small set of dirty rectangles keeps
 * unrelated changes from expanding into one large bounding-box upload.
 *
 * A small clip stack lets windows draw with absolute screen coordinates
 * while being confined to their own frame.
 */

#include <ciel/gfx/graphics.h>
#include <ciel/core/bus.h>
#include <ciel/mm/memory.h>
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/mm/user_vm.h>
#include <ciel/tty/console.h>
#include "../../resources/font_aa.h"

#define CLIP_STACK_DEPTH 16

static fb_info_t fb;
static const boot_info_t *firmware;
static size_t back_pages;
static uint32_t opt_band_mode = CIEL_OPT_AUTO;
static uint32_t opt_buf16_mode = CIEL_OPT_AUTO;
static bool userland_compositor;

uint32_t gfx_backbuffer_kib(void)
{
    return (uint32_t)(back_pages * (PAGE_SIZE / 1024));
}

size_t gfx_buffer_bytes(void)
{
    return back_pages * PAGE_SIZE;
}

static int pick_band_height(int width, int height)
{
    int bh = width <= 1024 ? 64 : width <= 1600 ? 48 : 32;
    return bh > height ? height : bh;
}

static void resolve_buffer(int width, int height, int hw_bpp, bool has_lfb,
                           bool has_scanout, int *out_band_h, int *out_buf_bpp)
{
    if (!userland_compositor || !has_lfb || has_scanout) {
        *out_band_h = 0;
        *out_buf_bpp = 32;
        return;
    }
    uint64_t total_ram = pmm_total_bytes();

    bool use_band = false;
    if (opt_band_mode == CIEL_OPT_ENABLED)
        use_band = true;
    else if (opt_band_mode == CIEL_OPT_AUTO)
        use_band = (total_ram <= 17ull * 1024 * 1024);

    bool use_16 = false;
    if (opt_buf16_mode == CIEL_OPT_ENABLED)
        use_16 = true;
    else if (opt_buf16_mode == CIEL_OPT_AUTO)
        use_16 = (hw_bpp == 16) || (total_ram <= 10ull * 1024 * 1024);

    *out_band_h = use_band ? pick_band_height(width, height) : 0;
    *out_buf_bpp = use_16 ? 16 : 32;
}

static size_t buffer_bytes_for(int width, int height, int band_h, int buf_bpp)
{
    int rows = band_h > 0 ? band_h : height;
    return (size_t)width * (size_t)rows * (size_t)(buf_bpp == 16 ? 2u : 4u);
}

void gfx_display_opts(ciel_display_opts_t *out)
{
    if (!out)
        return;
    out->band_mode = opt_band_mode;
    out->buf16_mode = opt_buf16_mode;
    out->band_active = fb.active && fb.band_h > 0 ? 1u : 0u;
    out->buf16_active = fb.active && fb.buf_bpp == 16 ? 1u : 0u;
    out->band_height = fb.active ? (uint32_t)fb.band_h : 0u;
    out->back_kib = gfx_backbuffer_kib();
}

void gfx_set_band_y(int band_y)
{
    if (fb.band_h <= 0) {
        fb.band_y = 0;
        return;
    }
    if (band_y < 0)
        band_y = 0;
    if (band_y >= fb.height)
        band_y = fb.height - 1;
    fb.band_y = band_y;
}
static const display_driver_t *registered_adapter;
static const display_driver_t *adapter;
static const display_scanout_t *scanout;
static const gpu3d_driver_t *gpu3d;
static display_hint_fn window_hint;
static bool fit_window;
static ciel_display_mode_t requested;
static uint64_t next_hint;
ciel_scanout_stats_t scanout_stats;
static uint32_t gfx_present_count, gfx_present_pixels, gfx_present_rects;
static uint32_t gfx_gpu_busy_us, gfx_gpu3d_busy_us;
static uint32_t gfx_gpu3d_draws, gfx_gpu3d_triangles;

void gfx_register_gpu3d(const gpu3d_driver_t *driver)
{
    gpu3d = driver;
}

void gfx_unregister_gpu3d(const gpu3d_driver_t *driver)
{
    if (gpu3d == driver)
        gpu3d = NULL;
}

bool gfx_has_gpu3d(void)
{
    return gpu3d != NULL && gpu3d->submit != NULL;
}

int gfx_gpu3d_submit(const ciel_gpu3d_submit_t *req,
                     const ciel_gpu3d_vert_t *verts,
                     uint32_t *pixels)
{
    if (!gpu3d || !gpu3d->submit)
        return CIEL_ERR_NOT_FOUND;
    if (!req || !pixels || !req->width || !req->height ||
        req->width > CIEL_GPU3D_MAX_WIDTH ||
        req->height > CIEL_GPU3D_MAX_HEIGHT ||
        (uint64_t)req->width * req->height > CIEL_GPU3D_MAX_PIXELS ||
        req->vertex_count > CIEL_GPU3D_MAX_VERTICES ||
        (req->vertex_count % 3u) != 0 ||
        (req->vertex_count && !verts))
        return CIEL_ERR_INVALID;
    uint64_t t0 = timer_monotonic_us();
    bool ok = gpu3d->submit(req, verts, pixels);
    uint32_t dt = (uint32_t)(timer_monotonic_us() - t0);
    gfx_gpu_busy_us += dt;
    if (!ok)
        return CIEL_ERR_IO;
    gfx_gpu3d_busy_us += dt;
    gfx_gpu3d_draws++;
    gfx_gpu3d_triangles += req->vertex_count / 3u;
    return 0;
}

void gfx_scanout_stats(ciel_scanout_stats_t *out)
{
    *out = scanout_stats;
    const char *name = scanout ? (scanout->copy ? "VirGL" : "VirtIO 2D") :
                       adapter ? adapter->name : "VBE";
    strlcpy(out->renderer, name, sizeof(out->renderer));
}

void gfx_gpu_info(ciel_gpu_info_t *out)
{
    memset(out, 0, sizeof(*out));
    const display_driver_t *drv = adapter ? adapter : registered_adapter;
    const char *aname = drv && drv->name ? drv->name : "VBE Firmware";
    const char *rname = scanout ? (scanout->copy ? "VirGL" : "VirtIO 2D") :
                        adapter ? adapter->name : "VBE";
    strlcpy(out->adapter, aname, sizeof(out->adapter));
    strlcpy(out->renderer, rname, sizeof(out->renderer));
    strlcpy(out->renderer_3d,
            gpu3d && gpu3d->name ? gpu3d->name : "Software (CPU)",
            sizeof(out->renderer_3d));
    out->width = (uint32_t)fb.width;
    out->height = (uint32_t)fb.height;
    out->bpp = (uint32_t)fb.bpp;
    out->pitch = (uint32_t)fb.pitch;
    out->backbuffer_kib = gfx_backbuffer_kib();
    out->fb_phys = (uint32_t)fb.phys;
    uint32_t scanout_kib = fb.active ? (uint32_t)(((uint64_t)fb.height * fb.pitch + 1023u) / 1024u) : 0;
    uint32_t gpu3d_kib = (gpu3d && gpu3d->vram_used_kib) ? gpu3d->vram_used_kib() : 0;
    out->vram_used_kib = scanout_kib + gpu3d_kib;
    out->vram_total_kib = drv && drv->vram_kib ? drv->vram_kib : scanout_kib;
    if (out->vram_total_kib && out->vram_used_kib > out->vram_total_kib)
        out->vram_used_kib = out->vram_total_kib;
    uint32_t flags = 0;
    if (gfx_uses_wc()) flags |= CIEL_GPU_FLAG_WC;
    if (scanout_stats.hardware_cursor) flags |= CIEL_GPU_FLAG_HW_CURSOR;
    if (gfx_can_accel()) flags |= CIEL_GPU_FLAG_ACCEL_2D;
    if (scanout) flags |= CIEL_GPU_FLAG_DMA;
    if (gfx_has_gpu3d()) flags |= CIEL_GPU_FLAG_ACCEL_3D;
    out->flags = flags;
    out->present_count = gfx_present_count;
    out->present_pixels = gfx_present_pixels;
    out->present_rects = gfx_present_rects;
    out->uptime_ms = (uint32_t)timer_ticks();
    out->gpu_busy_us = gfx_gpu_busy_us;
    out->gpu3d_busy_us = gfx_gpu3d_busy_us;
    out->gpu3d_draws = gfx_gpu3d_draws;
    out->gpu3d_triangles = gfx_gpu3d_triangles;
}
static rect_t    clip_stack[CLIP_STACK_DEPTH];
static int       clip_depth;
static rect_t    clip;
#define MAX_DIRTY_RECTS 32
static rect_t dirty_rects[MAX_DIRTY_RECTS];
static size_t dirty_count;
static rect_t solid;
static rect_t preview_src, preview_dst, preview_keep;
static bool wc;

void gfx_enable_wc(void)
{
    wc = true;
    klog("[gfx ] write combining enabled for firmware framebuffer pages\n");
}

bool gfx_uses_wc(void)
{
    return wc && fb.active && !scanout && fb.phys == firmware->framebuffer.address;
}

/* Mode setting */

void gfx_register_display(const display_driver_t *driver)
{
    registered_adapter = driver;
    adapter = driver;
}

const boot_framebuffer_t *gfx_boot_display(const boot_info_t *info)
{
    firmware = info;
    const boot_framebuffer_t *d = &info->framebuffer;
    bool mode = d->width >= 640 && d->width <= 4096 &&
                d->height >= 480 && d->height <= 4096;
    bool format = (d->bpp == 32 && d->red_shift == 16 && d->green_shift == 8) ||
                  (d->bpp == 16 && d->red_shift == 11 && d->green_shift == 5);
    unsigned bytes = d->bpp / 8;
    if (!mode || !format || d->blue_shift || d->pitch < d->width * bytes ||
        d->pitch > 65535 || ((d->pitch | d->address) & (bytes - 1)) ||
        d->address < 0x100000 || d->address > UINT32_MAX)
        return NULL;
    uint64_t end = d->address + d->height * d->pitch;
    if (end > 0x100000000ULL || (d->address < USER_MAP_END && end > USER_BASE))
        return NULL;
    /* Never draw into usable RAM, including the kernel and its heap. */
    for (unsigned i = 0; i < info->memory_count; i++) {
        const boot_memory_entry_t *e = &info->memory[i];
        if (e->type == BOOT_MEMORY_USABLE && e->length && e->base < end &&
            (e->base >= d->address || d->address - e->base < e->length))
            return NULL;
    }
    return d;
}

const boot_framebuffer_t *gfx_firmware_mode(void)
{
    return firmware ? gfx_boot_display(firmware) : NULL;
}

bool gfx_init(int width, int height, const boot_framebuffer_t *display)
{
    uintptr_t address = 0;
    bool native = adapter && adapter->probe(&address);

    if (display) {
        if (width != (int)display->width || height != (int)display->height)
            return false;
    } else if (!native || !adapter->set_mode) {
        return false;
    }

    size_t bytes = (size_t)width * (size_t)height * 4;
    size_t pages = ALIGN_UP(bytes, PAGE_SIZE) / PAGE_SIZE;
    uint32_t *back = pmm_alloc_contig(pages);
    if (!back) {
        klog("[gfx ] out of memory for the %dx%d back buffer\n", width, height);
        return false;
    }
    unsigned pitch = display ? display->pitch : 0;
    if (!display && !adapter->set_mode(width, height, 32, &pitch)) {
        adapter->disable();
        pmm_free_contig(back, pages);
        return false;
    }
    if (display && (!native || address != display->address))
        adapter = NULL;
    if (display && adapter && adapter->adopt && adapter->adopt(display))
        klog("[gfx ] native scanout at firmware geometry\n");
    back_pages = pages;
    fb.phys   = display ? (uintptr_t)display->address : address;
    fb.width  = width;
    fb.height = height;
    fb.bpp    = display ? display->bpp : 32;
    fb.buf_bpp = 32;
    fb.band_h = 0;
    fb.band_y = 0;
    fb.pitch  = pitch;
    fb.back   = back;
    fb.active = true;
    if (adapter && fb.bpp == 32)
        scanout = adapter->scanout;

    gfx_clip_reset();
    memset(fb.back, 0, (size_t)width * (size_t)height * 4);
    gfx_mark_all_dirty();
    gfx_present();
    if (!fb.phys && !scanout) {
        pmm_free_contig(back, pages);
        back_pages = dirty_count = 0;
        fb = (fb_info_t){0};
        return false;
    }
    klog("[gfx ] %dx%dx%d back buffer %p -> lfb 0x%08x\n", width, height,
         fb.bpp, fb.back, (uint32_t)fb.phys);
    if (adapter && adapter->virtual_modes && fb.phys)
        window_hint = guest_display_init();
    fit_window = window_hint != NULL;
    return true;
}

bool gfx_init_auto(void)
{
    if (fb.active)
        return true;
    if (!firmware)
        return false;
    adapter = registered_adapter;
    const boot_framebuffer_t *display = gfx_firmware_mode();
    const struct { uint16_t width, height; } modes[] = {
        { firmware->preferred_width, firmware->preferred_height },
        { firmware->suggested_width, firmware->suggested_height },
        { 640, 480 },
    };
    uint64_t free_bytes = pmm_free_bytes();
    for (size_t i = 0; i < (display ? 1 : ARRAY_SIZE(modes)); i++) {
        int w = display ? (int)display->width : modes[i].width;
        int h = display ? (int)display->height : modes[i].height;
        if (w < 640 || h < 480 || w > 4096 || h > 4096 ||
            (i && w == modes[i - 1].width && h == modes[i - 1].height))
            continue;
        size_t bytes = (size_t)w * (size_t)h * 4;
        if (!display && !i && bytes > free_bytes / 3 &&
            (w != firmware->suggested_width || h != firmware->suggested_height))
            continue;
        if (free_bytes < bytes + 3 * 1024 * 1024)
            continue;
        if (gfx_init(w, h, display))
            return true;
    }
    return false;
}

void gfx_shutdown(bool restore_console)
{
    if (fb.active) {
        gfx_hide_cursor();
        gfx_stop_scanout();
        if (fb.back && back_pages)
            pmm_free_contig(fb.back, back_pages);
        fb = (fb_info_t){0};
        back_pages = 0;
        userland_compositor = false;
        dirty_count = 0;
        scanout = NULL;
        window_hint = NULL;
        fit_window = false;
    }
    if (restore_console) {
        const boot_framebuffer_t *display = gfx_firmware_mode();
        if (!display && registered_adapter && registered_adapter->disable)
            registered_adapter->disable();
        adapter = registered_adapter;
        console_init(display);
        console_clear();
    }
}

static bool reconfigure_buffer(void)
{
    if (!fb.active || !fb.back)
        return false;
    int new_band_h = 0, new_buf_bpp = 32;
    resolve_buffer(fb.width, fb.height, fb.bpp, fb.phys != 0, scanout != NULL,
                   &new_band_h, &new_buf_bpp);
    size_t new_bytes = buffer_bytes_for(fb.width, fb.height, new_band_h, new_buf_bpp);
    size_t new_pages = ALIGN_UP(new_bytes, PAGE_SIZE) / PAGE_SIZE;
    if (new_band_h == fb.band_h && new_buf_bpp == fb.buf_bpp && new_pages == back_pages)
        return true;

    uint32_t *back = fb.back;
    if (new_pages > back_pages) {
        if (!pmm_extend_contig(back, back_pages, new_pages - back_pages)) {
            if (pmm_free_bytes() < new_pages * PAGE_SIZE + 512 * 1024)
                return false;
            back = pmm_alloc_contig(new_pages);
            if (!back)
                return false;
            pmm_free_contig(fb.back, back_pages);
        }
    } else if (new_pages < back_pages) {
        pmm_free_contig((uint8_t *)back + new_pages * PAGE_SIZE, back_pages - new_pages);
    }

    fb.back = back;
    back_pages = new_pages;
    fb.band_h = new_band_h;
    fb.buf_bpp = new_buf_bpp;
    fb.band_y = 0;
    memset(fb.back, 0, new_bytes);
    klog("[gfx ] buffer %dx%d %ubpp (%s, %u KiB)\n",
         fb.width, fb.height, (unsigned)fb.buf_bpp,
         fb.band_h ? "band" : "full", gfx_backbuffer_kib());
    return true;
}

bool gfx_reconfigure_userland(bool active)
{
    userland_compositor = active;
    if (!fb.active)
        return true;
    return reconfigure_buffer();
}

bool gfx_set_display_opts(uint32_t band_mode, uint32_t buf16_mode)
{
    if (band_mode > CIEL_OPT_ENABLED || buf16_mode > CIEL_OPT_ENABLED)
        return false;
    uint32_t old_band = opt_band_mode;
    uint32_t old_buf16 = opt_buf16_mode;
    opt_band_mode = band_mode;
    opt_buf16_mode = buf16_mode;
    if (fb.active && !reconfigure_buffer()) {
        opt_band_mode = old_band;
        opt_buf16_mode = old_buf16;
        return false;
    }
    return true;
}

static bool usable(ciel_display_mode_t m)
{
    /* Without a linear fallback a failed scanout switch cannot be rolled
     * back by restoring VGA registers. Keep the negotiated boot mode. */
    if (!adapter || !adapter->supports || !fb.phys || m.width < 640 || m.height < 480 || m.width > 4096 ||
        m.height > 4096 || m.hz || (m.bpp != 16 && m.bpp != 32))
        return false;
    if (!adapter->virtual_modes && firmware->preferred_width && firmware->preferred_height &&
        (m.width > firmware->preferred_width || m.height > firmware->preferred_height))
        return false;
    int bh = 0, bbpp = 32;
    resolve_buffer(m.width, m.height, m.bpp, true,
                   m.bpp == 32 && adapter->scanout != NULL, &bh, &bbpp);
    size_t bytes = buffer_bytes_for(m.width, m.height, bh, bbpp);
    return (bytes <= back_pages * PAGE_SIZE ||
            pmm_free_bytes() >= bytes - back_pages * PAGE_SIZE + 2 * 1024 * 1024) &&
           adapter->supports(m.width, m.height, m.bpp);
}

static void offer(ciel_display_modes_t *list, ciel_display_mode_t mode)
{
    if (list->count >= CIEL_DISPLAY_MODES || !usable(mode))
        return;
    for (unsigned i = 0; i < list->count; i++)
        if (!memcmp(&list->modes[i], &mode, sizeof(mode)))
            return;
    list->modes[list->count++] = mode;
}

bool gfx_modes(ciel_display_modes_t *list)
{
    if (!fb.active || !firmware)
        return false;
    memset(list, 0, sizeof(*list));
    list->current = (ciel_display_mode_t){fb.width, fb.height, fb.bpp, 0};
    list->modes[list->count++] = list->current;
    /* Virtual scanouts are programmable even when GOP has no VBE list. */
    if (adapter && adapter->virtual_modes) {
        static const uint16_t sizes[][2] = {
            {640, 480}, {800, 600}, {896, 504}, {960, 540}, {1024, 576}, {1024, 768},
            {1152, 648}, {1280, 720}, {1280, 800}, {1360, 768}, {1366, 768},
            {1440, 810}, {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}
        };
        for (unsigned i = 0; i < ARRAY_SIZE(sizes); i++)
            for (unsigned depth = 32; depth; depth -= 16)
                offer(list, (ciel_display_mode_t){sizes[i][0], sizes[i][1], depth, 0});
    }
    if (firmware->preferred_width)
        offer(list, (ciel_display_mode_t){firmware->preferred_width,
              firmware->preferred_height, 32, 0});
    for (unsigned i = 0; i < MIN(firmware->mode_count, BOOT_DISPLAY_MODES); i++)
        offer(list, (ciel_display_mode_t){firmware->modes[i].width, firmware->modes[i].height,
              firmware->modes[i].bpp, 0});
    return true;
}

static bool switch_mode(ciel_display_mode_t mode)
{
    if (mode.width == fb.width && mode.height == fb.height && mode.bpp == fb.bpp)
        return true;
    if (!usable(mode))
        return false;
    int width = mode.width, height = mode.height;
    int new_band_h = 0, new_buf_bpp = 32;
    resolve_buffer(width, height, mode.bpp, fb.phys != 0,
                   mode.bpp == 32 && adapter->scanout != NULL,
                   &new_band_h, &new_buf_bpp);
    size_t bytes = buffer_bytes_for(width, height, new_band_h, new_buf_bpp);
    /* Retain the active buffer through mode validation. Prefer growing
     * into the pages returned by a previous switch to a smaller mode. */
    size_t pages = ALIGN_UP(bytes, PAGE_SIZE) / PAGE_SIZE;
    uint32_t *back = fb.back;
    if (pages > back_pages && !pmm_extend_contig(back, back_pages, pages - back_pages)) {
        /* usable() reserves 2 MiB after the switch. The old buffer is
         * released immediately after validation, not held by the desktop. */
        if (pmm_free_bytes() < pages * PAGE_SIZE + 512 * 1024)
            return false;
        back = pmm_alloc_contig(pages);
        if (!back)
            return false;
    }
    gfx_stop_scanout();
    unsigned pitch;
    if (!adapter->set_mode(width, height, mode.bpp, &pitch)) {
        if (back != fb.back)
            pmm_free_contig(back, pages);
        else if (pages > back_pages)
            pmm_free_contig((uint8_t *)back + back_pages * PAGE_SIZE, pages - back_pages);
        if (adapter->set_mode(fb.width, fb.height, fb.bpp, &pitch)) {
            fb.pitch = pitch;
            if (fb.bpp == 32)
                scanout = adapter->scanout;
            gfx_mark_all_dirty();
            gfx_present();
        } else
            klog("[gfx ] failed to restore prior mode\n");
        return false;
    }
    if (back != fb.back)
        pmm_free_contig(fb.back, back_pages);
    else if (pages < back_pages)
        pmm_free_contig((uint8_t *)back + pages * PAGE_SIZE, back_pages - pages);
    back_pages = pages;
    fb.width = width;
    fb.height = height;
    fb.pitch = pitch;
    fb.bpp = mode.bpp;
    fb.buf_bpp = new_buf_bpp;
    fb.band_h = new_band_h;
    fb.band_y = 0;
    fb.back = back;
    if (fb.bpp == 32)
        scanout = adapter->scanout;
    memset(fb.back, 0, bytes);
    gfx_clip_reset();
    if (fb.band_h > 0) {
        for (int by = 0; by < height; by += fb.band_h) {
            fb.band_y = by;
            gfx_mark_dirty(0, by, width, MIN(fb.band_h, height - by));
            gfx_present();
        }
        fb.band_y = 0;
    } else {
        gfx_mark_all_dirty();
        gfx_present();
    }
    klog("[gfx ] applied %dx%dx%d pitch=%u (%s %ubpp, %u KiB)\n",
         width, height, fb.bpp, pitch, fb.band_h ? "band" : "full",
         (unsigned)fb.buf_bpp, gfx_backbuffer_kib());
    bus_publish(&(bus_event_t){ BUS_DISPLAY_CHANGED, (uint32_t)width,
                                (uint32_t)height, 0 });
    return true;
}

bool gfx_resize(ciel_display_mode_t mode)
{
    ciel_display_modes_t list;
    if (!gfx_modes(&list))
        return false;
    for (unsigned i = 0; i < list.count; i++)
        if (!memcmp(&mode, &list.modes[i], sizeof(mode)))
            return switch_mode(mode);
    return false;
}

unsigned gfx_fit_status(void)
{
    return !window_hint ? CIEL_FIT_UNAVAILABLE : fit_window ? CIEL_FIT_AUTO : CIEL_FIT_FIXED;
}

bool gfx_set_fit(bool enabled)
{
    if (enabled && !window_hint)
        return false;
    fit_window = enabled;
    next_hint = 0;
    return true;
}

bool gfx_poll_window(uint64_t now)
{
    if (!window_hint || now < next_hint)
        return false;
    bool refresh = !next_hint;
    next_hint = now + 125;
    unsigned w, h;
    if (window_hint(&w, &h) && w >= 640 && h >= 480 && w <= 4096 && h <= 4096) {
        refresh |= requested.width != w || requested.height != h;
        requested = (ciel_display_mode_t){w, h, 32, 0};
    }
    if (!fit_window || !refresh || !requested.width ||
        (requested.width == fb.width && requested.height == fb.height))
        return false;
    return switch_mode(requested);
}

const fb_info_t *gfx_info(void)
{
    return &fb;
}

bool gfx_active(void)
{
    return fb.active;
}

int gfx_width(void)
{
    return fb.width;
}

int gfx_height(void)
{
    return fb.height;
}

/* Presentation */

bool gfx_can_accel(void)
{
    return fb.active && fb.bpp == 32 && adapter &&
           (scanout ? scanout->copy != NULL : adapter->accel != NULL);
}

static void copy_row(volatile uint32_t *dst, const uint32_t *src, int width)
{
    int x = 0;
    for (; x + 8 <= width; x += 8) {
        dst[x] = src[x];
        dst[x+1] = src[x+1];
        dst[x+2] = src[x+2];
        dst[x+3] = src[x+3];
        dst[x+4] = src[x+4];
        dst[x+5] = src[x+5];
        dst[x+6] = src[x+6];
        dst[x+7] = src[x+7];
    }
    for (; x < width; x++)
        dst[x] = src[x];
}

/* Move only clean pixels. Mirror the device copy in ordinary RAM so later
 * partial repaints and cursor restoration still see the canonical frame. */
bool gfx_move_rect(rect_t src, int x, int y)
{
    gfx_end_preview(); /* Overlapping moves borrow the same host texture. */
    rect_t dst = rect_make(x, y, src.w, src.h);
    if (!gfx_can_accel() || dirty_count || rect_empty(src) ||
        MIN(src.x, x) < 0 || MIN(src.y, y) < 0 ||
        MAX(src.x, x) > fb.width - src.w || MAX(src.y, y) > fb.height - src.h ||
        !(scanout ? scanout->copy(dst, src) : adapter->accel(dst, &src, 0)))
        return false;
    scanout_stats.copies++;
    bool simd = src.w >= 64 && arch_pixel_simd();
    for (int i = 0; i < src.h; i++) {
        int row = y > src.y ? src.h - 1 - i : i;
        uint32_t *from = fb.back + (src.y + row) * fb.width + src.x;
        uint32_t *to = fb.back + (y + row) * fb.width + x;
        if (y == src.y && x > src.x) {
            int j = src.w;
            for (; j >= 8; j -= 8) {
                to[j-1] = from[j-1]; to[j-2] = from[j-2];
                to[j-3] = from[j-3]; to[j-4] = from[j-4];
                to[j-5] = from[j-5]; to[j-6] = from[j-6];
                to[j-7] = from[j-7]; to[j-8] = from[j-8];
            }
            while (j) {
                j--;
                to[j] = from[j];
            }
        } else if (simd) {
            arch_copy_pixels(to, from, src.w);
        } else {
            copy_row(to, from, src.w);
        }
    }
    return true;
}

void gfx_end_preview(void)
{
    preview_src = preview_keep = (rect_t){0};
}

void gfx_begin_preview(rect_t src)
{
    gfx_end_preview();
    if (scanout && scanout->snapshot && scanout_stats.hardware_cursor &&
        !dirty_count && !rect_empty(src) && src.x >= 0 && src.y >= 0 &&
        src.x + src.w <= fb.width && src.y + src.h <= fb.height &&
        scanout->snapshot(src))
        preview_src = src;
}

void gfx_preview_hint(rect_t dst, int grip)
{
    if (!preview_src.w || dst.w != clip.w || dst.h != clip.h)
        return;
    /* Repaint both the scaled old grip and the new grip from RAM. */
    int bottom = MAX(grip, (grip * dst.h + preview_src.h - 1) / preview_src.h);
    if (bottom < dst.h) {
        preview_dst = preview_keep = dst;
        preview_keep.h -= bottom;
    }
}

/* A retained surface can identify uniform spans without scanning pixels.
 * Later damage (including cursor and overlays) invalidates the hint. */
void gfx_solid_hint(rect_t area)
{
    area = rect_intersect(area, clip);
    if (area.w * area.h > MAX(16384, solid.w * solid.h))
        solid = area;
}

void gfx_mark_dirty(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0)
        return;
    rect_t r = rect_intersect(rect_make(x, y, w, h),
                              rect_make(0, 0, fb.width, fb.height));
    if (rect_empty(r))
        return;
    if (solid.w && !rect_empty(rect_intersect(solid, r)))
        solid = (rect_t){0};
    if (preview_keep.w && !rect_empty(rect_intersect(preview_keep, r)))
        preview_keep = (rect_t){0};

    for (size_t i = 0; i < dirty_count;) {
        rect_t old = dirty_rects[i];
        if (r.x > old.x + old.w || old.x > r.x + r.w ||
            r.y > old.y + old.h || old.y > r.y + r.h) {
            i++;
            continue;
        }
        if (old.x <= r.x && old.y <= r.y && old.x + old.w >= r.x + r.w &&
            old.y + old.h >= r.y + r.h)
            return;
        int x0 = MIN(old.x, r.x);
        int y0 = MIN(old.y, r.y);
        int x1 = MAX(old.x + old.w, r.x + r.w);
        int y1 = MAX(old.y + old.h, r.y + r.h);
        /* A thin strip touching the taskbar need not upload the entire screen. */
        int cost = old.w * old.h + r.w * r.h;
        if ((x1 - x0) * (y1 - y0) > cost + cost / 8 + 256) {
            i++;
            continue;
        }
        r = rect_make(x0, y0, x1 - x0, y1 - y0);
        dirty_rects[i] = dirty_rects[--dirty_count];
        i = 0;
    }
    if (dirty_count < MAX_DIRTY_RECTS) {
        dirty_rects[dirty_count++] = r;
        return;
    }
    /* Too many small regions: one bounded upload is cheaper than bookkeeping. */
    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    for (size_t i = 0; i < dirty_count; i++) {
        x0 = MIN(x0, dirty_rects[i].x);
        y0 = MIN(y0, dirty_rects[i].y);
        x1 = MAX(x1, dirty_rects[i].x + dirty_rects[i].w);
        y1 = MAX(y1, dirty_rects[i].y + dirty_rects[i].h);
    }
    dirty_rects[0] = rect_make(x0, y0, x1 - x0, y1 - y0);
    dirty_count = 1;
}

void gfx_mark_all_dirty(void)
{
    preview_keep = (rect_t){0};
    solid = (rect_t){0};
    dirty_rects[0] = rect_make(0, 0, fb.width, fb.height);
    dirty_count = 1;
}

static void upload(rect_t r)
{
    volatile uint8_t *lfb = (volatile uint8_t *)fb.phys;
    bool simd = r.w >= 64 && fb.bpp == 32 && fb.buf_bpp == 32 && arch_pixel_simd();
    int max_rows = fb.band_h > 0 ? fb.band_h : fb.height;
    for (int y = r.y; y < r.y + r.h; y++) {
        int sy = fb.band_h > 0 ? (y - fb.band_y) : y;
        if (sy < 0 || sy >= max_rows)
            continue;
        volatile uint8_t *row = lfb + (size_t)y * fb.pitch;
        if (fb.buf_bpp == 16) {
            const uint16_t *src16 = (const uint16_t *)fb.back + (size_t)sy * fb.width + r.x;
            if (fb.bpp == 16) {
                volatile uint16_t *dst = (volatile uint16_t *)row + r.x;
                for (int x = 0; x < r.w; x++)
                    dst[x] = src16[x];
            } else {
                volatile uint32_t *dst = (volatile uint32_t *)row + r.x;
                for (int x = 0; x < r.w; x++)
                    dst[x] = rgb565_to_888(src16[x]);
            }
        } else {
            const uint32_t *src = fb.back + (size_t)sy * fb.width + r.x;
            if (fb.bpp == 16) {
                volatile uint16_t *dst = (volatile uint16_t *)row + r.x;
                for (int x = 0; x < r.w; x++)
                    dst[x] = rgb565(src[x]);
            } else if (simd) {
                arch_copy_pixels((volatile uint32_t *)row + r.x, src, r.w);
            } else {
                copy_row((volatile uint32_t *)row + r.x, src, r.w);
            }
        }
    }
}

void gfx_stop_scanout(void)
{
    gfx_end_preview();
    if (adapter && adapter->stop_updates)
        adapter->stop_updates();
    if (scanout)
        scanout->stop();
    scanout_stats.hardware_cursor = 0;
    scanout = NULL;
}

bool gfx_cursor(int x, int y, cursor_pixel_fn pixel, unsigned w, unsigned h)
{
    if (!adapter)
        return false;
    display_cursor_fn cursor = scanout ? scanout->cursor : adapter->cursor;
    scanout_stats.hardware_cursor = cursor && cursor(x, y, pixel, w, h);
    return scanout_stats.hardware_cursor;
}

static void fallback(void)
{
    gfx_stop_scanout();
    scanout_stats.fallbacks++;
    if (fb.phys)
        klog("[gfx ] scanout failed, restoring linear framebuffer\n");
    else
        klog("[gfx ] standalone scanout lost\n");
    gfx_mark_all_dirty();
}

void gfx_hide_cursor(void)
{
    if (scanout_stats.hardware_cursor)
        gfx_cursor(-1, -1, NULL, 0, 0);
}

void gfx_display_sleep(bool off)
{
    if (scanout && scanout->blank && !scanout->blank(&fb, off))
        fallback();
}

bool gfx_uploading(void)
{
    return scanout && scanout->uploading && scanout->uploading();
}

void gfx_poll(void)
{
    if (scanout && scanout->poll && !scanout->poll()) {
        fallback();
        gfx_present();
    }
}

uint32_t gfx_present(void)
{
    if (!fb.active || dirty_count == 0)
        return 0;
    if (!scanout && !fb.phys)
        return 0;
    uint64_t t0 = timer_monotonic_us();
    gfx_present_count++;
    gfx_present_rects += (uint32_t)dirty_count;

    if (scanout) {
        if (preview_keep.w) {
            if (scanout->scale(preview_dst, preview_src, preview_keep))
                scanout_stats.copies++;
            preview_keep = (rect_t){0};
        } else if (solid.w && !preview_src.w && scanout->fill &&
                   scanout->fill(solid, fb.width))
            scanout_stats.fills++;
        solid = (rect_t){0};
        if (scanout->present(&fb, dirty_rects, dirty_count)) {
            dirty_count = 0;
            gfx_gpu_busy_us += (uint32_t)(timer_monotonic_us() - t0);
            return 0; /* No CPU upload to the linear framebuffer. */
        }
        fallback();
        if (!fb.phys) {
            gfx_gpu_busy_us += (uint32_t)(timer_monotonic_us() - t0);
            return 0;
        }
    }
    uint32_t pixels = 0;
    rect_t skip = {0};
    if (solid.w && gfx_can_accel() &&
        adapter->accel(solid, NULL, fb.back[solid.y * fb.width + solid.x])) {
        skip = solid;
        scanout_stats.fills++;
    }
    solid = (rect_t){0};
    for (size_t i = 0; i < dirty_count; i++) {
        if (!skip.w) {
            pixels += dirty_rects[i].w * dirty_rects[i].h;
            upload(dirty_rects[i]);
            continue;
        }
        rect_t parts[4];
        unsigned n = rect_subtract(dirty_rects[i], skip, parts);
        for (unsigned j = 0; j < n; j++) {
            pixels += parts[j].w * parts[j].h;
            upload(parts[j]);
        }
    }
    if (wc)
        __asm__ volatile("sfence" ::: "memory");
    if (adapter && adapter->update)
        adapter->update(dirty_rects, dirty_count);
    gfx_present_pixels += pixels;
    dirty_count = 0;
    gfx_gpu_busy_us += (uint32_t)(timer_monotonic_us() - t0);
    return pixels;
}

/* Clipping */

void gfx_clip_reset(void)
{
    clip_depth = 0;
    clip       = rect_make(0, 0, fb.width, fb.height);
}

void gfx_clip_push(rect_t r)
{
    if (clip_depth >= CLIP_STACK_DEPTH) {
        klog("[gfx ] clip stack overflow\n");
        return;
    }
    clip_stack[clip_depth++] = clip;
    clip                     = rect_intersect(clip, r);
}

void gfx_clip_pop(void)
{
    if (clip_depth <= 0)
        return;
    clip = clip_stack[--clip_depth];
}

rect_t gfx_clip_current(void)
{
    return clip;
}

/* Primitives */

void gfx_pixel(int x, int y, color_t color)
{
    if (!fb.active)
        return;
    if (!rect_contains(clip, x, y))
        return;
    fb.back[(size_t)y * fb.width + x] = color;
    gfx_mark_dirty(x, y, 1, 1);
}

void gfx_fill_rect(int x, int y, int w, int h, color_t color)
{
    if (!fb.active)
        return;
    rect_t r = rect_intersect(rect_make(x, y, w, h), clip);
    if (rect_empty(r))
        return;

    bool simd = r.w >= 64 && arch_pixel_simd();
    for (int row = r.y; row < r.y + r.h; row++) {
        uint32_t *p = fb.back + (size_t)row * fb.width + r.x;
        if (simd)
            arch_fill_pixels(p, color, r.w);
        else
            for (int col = 0; col < r.w; col++)
                p[col] = color;
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

void gfx_clear(color_t color)
{
    gfx_fill_rect(0, 0, fb.width, fb.height, color);
}

void gfx_hline(int x, int y, int w, color_t color)
{
    gfx_fill_rect(x, y, w, 1, color);
}

void gfx_vline(int x, int y, int h, color_t color)
{
    gfx_fill_rect(x, y, 1, h, color);
}

void gfx_rect(int x, int y, int w, int h, color_t color)
{
    if (w <= 0 || h <= 0)
        return;
    gfx_hline(x, y, w, color);
    gfx_hline(x, y + h - 1, w, color);
    gfx_vline(x, y, h, color);
    gfx_vline(x + w - 1, y, h, color);
}

void gfx_gradient_v(int x, int y, int w, int h, color_t top, color_t bottom)
{
    rect_t area = rect_intersect(rect_make(x, y, w, h), clip);
    if (!fb.active || rect_empty(area))
        return;
    int r0 = (int)RGB_R(top), g0 = (int)RGB_G(top), b0 = (int)RGB_B(top);
    int r1 = (int)RGB_R(bottom), g1 = (int)RGB_G(bottom), b1 = (int)RGB_B(bottom);

    /* Interpolate relative to the original rectangle, not the dirty strip. */
    for (int py = area.y; py < area.y + area.h; py++) {
        int i = py - y;
        int r = r0 + (r1 - r0) * i / h;
        int g = g0 + (g1 - g0) * i / h;
        int b = b0 + (b1 - b0) * i / h;
        color_t *row = fb.back + (size_t)py * fb.width + area.x;
        color_t color = RGB(r, g, b);
        for (int j = 0; j < area.w; j++)
            row[j] = color;
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
}

void gfx_bevel(int x, int y, int w, int h, color_t light, color_t dark)
{
    if (w <= 0 || h <= 0)
        return;
    gfx_hline(x, y, w, light);
    gfx_vline(x, y, h, light);
    gfx_hline(x, y + h - 1, w, dark);
    gfx_vline(x + w - 1, y, h, dark);
}

void gfx_blend_rect(int x, int y, int w, int h, color_t color, uint8_t alpha)
{
    if (!fb.active)
        return;
    rect_t r = rect_intersect(rect_make(x, y, w, h), clip);
    if (rect_empty(r))
        return;

    uint32_t sr = RGB_R(color), sg = RGB_G(color), sb = RGB_B(color);
    for (int row = r.y; row < r.y + r.h; row++) {
        uint32_t *p = fb.back + (size_t)row * fb.width + r.x;
        for (int col = 0; col < r.w; col++) {
            uint32_t d  = p[col];
            uint32_t dr = RGB_R(d), dg = RGB_G(d), db = RGB_B(d);
            uint32_t nr = (sr * alpha + dr * (255 - alpha)) / 255;
            uint32_t ng = (sg * alpha + dg * (255 - alpha)) / 255;
            uint32_t nb = (sb * alpha + db * (255 - alpha)) / 255;
            p[col]      = RGB(nr, ng, nb);
        }
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

void gfx_blit_opaque(int x, int y, const uint32_t *pixels, int width, int height)
{
    if (!fb.active || !pixels || width <= 0 || height <= 0)
        return;
    rect_t r = rect_intersect(rect_make(x, y, width, height), clip);
    if (rect_empty(r))
        return;
    for (int py = r.y; py < r.y + r.h; py++)
        memcpy(fb.back + (size_t)py * fb.width + r.x,
               pixels + (size_t)(py - y) * width + r.x - x,
               (size_t)r.w * sizeof(uint32_t));
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

static inline uint32_t blend_rgb(uint32_t a, uint32_t b, unsigned t)
{
    unsigned rb = ((a & 0xff00ffu) * (256u - t) + (b & 0xff00ffu) * t + 0x800080u) >> 8;
    unsigned g = ((a & 0x00ff00u) * (256u - t) + (b & 0x00ff00u) * t + 0x008000u) >> 8;
    return (rb & 0xff00ffu) | (g & 0x00ff00u);
}

void gfx_blend_pixel(int x, int y, color_t color, uint8_t alpha)
{
    if (!fb.active || !alpha || !rect_contains(clip, x, y))
        return;
    uint32_t *p = fb.back + (size_t)y * fb.width + x;
    *p = alpha == 255 ? color : blend_rgb(*p, color, (unsigned)alpha + (alpha >> 7));
    gfx_mark_dirty(x, y, 1, 1);
}

void gfx_drop_shadow(rect_t r, int spread, uint8_t alpha)
{
    if (spread < 1)
        return;
    if (spread > 6)
        spread = 6;
    for (int i = spread; i >= 1; i--) {
        uint8_t a = (uint8_t)((unsigned)alpha * (unsigned)(spread + 1 - i) / (unsigned)(spread * 2));
        if (!a)
            continue;
        gfx_blend_rect(r.x - i + 2, r.y + i + 2, r.w + i * 2 - 2, r.h + 2, 0x05080f, a);
    }
}

void gfx_fill_circle(int cx, int cy, int radius, color_t color)
{
    if (radius <= 0)
        return;
    int r2 = radius * radius;
    int outer2 = (radius + 1) * (radius + 1);
    for (int dy = -radius - 1; dy <= radius + 1; dy++) {
        for (int dx = -radius - 1; dx <= radius + 1; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 <= r2) {
                gfx_pixel(cx + dx, cy + dy, color);
            } else if (d2 < outer2) {
                int span = outer2 - r2;
                uint8_t a = (uint8_t)(255 * (outer2 - d2) / span);
                gfx_blend_pixel(cx + dx, cy + dy, color, a);
            }
        }
    }
}

/* Center-crop an opaque image. Use the same fixed-point sampling grid
 * for every damage rectangle so a window move cannot leave seams. */
void gfx_cover_image(rect_t dst, const uint32_t *pixels, unsigned width, unsigned height)
{
    rect_t r = rect_intersect(dst, clip);
    if (!fb.active || !pixels || !width || !height || rect_empty(r))
        return;
    unsigned step = MIN((width << 16) / dst.w, (height << 16) / dst.h);
    unsigned x0 = ((width << 16) - step * dst.w) / 2 + step * (r.x - dst.x);
    unsigned v = ((height << 16) - step * dst.h) / 2 + step * (r.y - dst.y);
    for (int y = r.y; y < r.y + r.h; y++, v += step) {
        const uint32_t *a = pixels + (v >> 16) * width;
        const uint32_t *b = (v >> 16) + 1 < height ? a + width : a;
        uint32_t *out = fb.back + (size_t)y * fb.width + r.x;
        unsigned u = x0;
        for (int x = 0; x < r.w; x++, u += step) {
            unsigned i = u >> 16, j = MIN(i + 1, width - 1), t = (u >> 8) & 255;
            out[x] = blend_rgb(blend_rgb(a[i], a[j], t), blend_rgb(b[i], b[j], t), (v >> 8) & 255);
        }
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

void gfx_blit_image(rect_t dst, const uint32_t *pixels, int width, int height)
{
    if (!fb.active || !pixels || width <= 0 || height <= 0 || dst.w <= 0 ||
        dst.h <= 0)
        return;
    rect_t r = rect_intersect(dst, clip);
    if (rect_empty(r))
        return;
    for (int y = r.y; y < r.y + r.h; y++) {
        int sy = (int)(((int64_t)(y - dst.y) * height) / dst.h);
        if (sy >= height)
            sy = height - 1;
        for (int x = r.x; x < r.x + r.w; x++) {
            int sx = (int)(((int64_t)(x - dst.x) * width) / dst.w);
            if (sx >= width)
                sx = width - 1;
            uint32_t source = pixels[(size_t)sy * width + sx];
            uint32_t alpha = source >> 24;
            uint32_t *target = fb.back + (size_t)y * fb.width + x;
            if (alpha == 255) {
                *target = source & 0x00ffffff;
            } else if (alpha) {
                uint32_t dest = *target;
                uint32_t sr = (source >> 16) & 0xff;
                uint32_t sg = (source >> 8) & 0xff;
                uint32_t sb = source & 0xff;
                uint32_t dr = (dest >> 16) & 0xff;
                uint32_t dg = (dest >> 8) & 0xff;
                uint32_t db = dest & 0xff;
                *target = RGB((sr * alpha + dr * (255 - alpha)) / 255,
                              (sg * alpha + dg * (255 - alpha)) / 255,
                              (sb * alpha + db * (255 - alpha)) / 255);
            }
        }
    }
    gfx_mark_dirty(r.x, r.y, r.w, r.h);
}

/* Text */

static uint8_t next_latin1(const char **sp, size_t *rem)
{
    const uint8_t *p = (const uint8_t *)*sp;
    uint8_t b0 = *p++;
    if (rem)
        (*rem)--;
    if ((b0 & 0xfeu) == 0xc2u && (!rem || *rem) && (*p & 0xc0u) == 0x80u) {
        uint8_t b1 = *p++;
        if (rem)
            (*rem)--;
        *sp = (const char *)p;
        return (uint8_t)(((b0 & 0x03u) << 6) | (b1 & 0x3fu));
    }
    *sp = (const char *)p;
    return b0;
}

static int draw_aa_glyph(const font_aa_face_t *face, int x, int y, uint8_t code,
                         color_t fg, unsigned opacity, bool dirty)
{
    const font_aa_glyph_t *g = &face->glyphs[code];
    if (!fb.active || !g->width || !g->height)
        return g->advance;

    int gx = x + g->xoff;
    int gy = y + g->yoff;
    rect_t r = rect_intersect(rect_make(gx, gy, g->width, g->height), clip);
    if (rect_empty(r))
        return g->advance;

    const uint8_t *src = face->pixels + g->offset;
    for (int row = r.y; row < r.y + r.h; row++) {
        uint32_t *p = fb.back + (size_t)row * fb.width;
        unsigned base = (unsigned)(row - gy) * g->width;
        for (int col = r.x; col < r.x + r.w; col++) {
            unsigned idx = base + (unsigned)(col - gx);
            uint8_t byte = src[idx >> 1];
            unsigned a = (idx & 1u) ? (byte & 0x0fu) : (byte >> 4);
            if (!a)
                continue;
            if (a == 15u && opacity >= 256u)
                p[col] = fg;
            else
                p[col] = blend_rgb(p[col], fg, (a * opacity + 7u) / 15u);
        }
    }
    if (dirty)
        gfx_mark_dirty(r.x, r.y, r.w, r.h);
    return g->advance;
}

static void draw_aa_run(const font_aa_face_t *face, int x, int y, const char *s,
                        size_t limit, bool bounded, color_t fg, unsigned opacity)
{
    if (!fb.active || !s || !opacity)
        return;
    int start = x;
    size_t rem = limit;
    while (*s && (!bounded || rem)) {
        uint8_t code = next_latin1(&s, bounded ? &rem : NULL);
        x += draw_aa_glyph(face, x, y, code, fg, opacity, false);
    }
    if (x > start) {
        rect_t r = rect_intersect(rect_make(start - 2, y, x - start + 4, face->height), clip);
        if (!rect_empty(r))
            gfx_mark_dirty(r.x, r.y, r.w, r.h);
    }
}

static int measure_aa_run(const font_aa_face_t *face, const char *s,
                          size_t limit, bool bounded)
{
    if (!s)
        return 0;
    int w = 0;
    size_t rem = limit;
    while (*s && (!bounded || rem)) {
        uint8_t code = next_latin1(&s, bounded ? &rem : NULL);
        w += face->glyphs[code].advance;
    }
    return w;
}

void gfx_char(int x, int y, char c, color_t fg)
{
    draw_aa_glyph(&font_aa_mono, x, y, (uint8_t)c, fg, 256u, true);
}

void gfx_char_bg(int x, int y, char c, color_t fg, color_t bg)
{
    gfx_fill_rect(x, y, FONT_W, FONT_H, bg);
    draw_aa_glyph(&font_aa_mono, x, y, (uint8_t)c, fg, 256u, true);
}

void gfx_text(int x, int y, const char *s, color_t fg)
{
    draw_aa_run(&font_aa_ui, x, y, s, 0, false, fg, 256u);
}

void gfx_text_alpha(int x, int y, const char *s, color_t fg, uint8_t alpha)
{
    draw_aa_run(&font_aa_ui, x, y, s, 0, false, fg, (unsigned)alpha + (alpha >> 7));
}

void gfx_text_bg(int x, int y, const char *s, color_t fg, color_t bg)
{
    if (!fb.active || !s)
        return;
    int len = (int)strlen(s);
    if (len > 0)
        gfx_fill_rect(x, y, len * FONT_W, FONT_H, bg);
    draw_aa_run(&font_aa_mono, x, y, s, 0, false, fg, 256u);
}

void gfx_text_n(int x, int y, const char *s, size_t n, color_t fg)
{
    draw_aa_run(&font_aa_ui, x, y, s, n, true, fg, 256u);
}

void gfx_text_n_alpha(int x, int y, const char *s, size_t n, color_t fg, uint8_t alpha)
{
    draw_aa_run(&font_aa_ui, x, y, s, n, true, fg, (unsigned)alpha + (alpha >> 7));
}

void gfx_text_bold(int x, int y, const char *s, color_t fg)
{
    draw_aa_run(&font_aa_ui_bold, x, y, s, 0, false, fg, 256u);
}

void gfx_text_bold_alpha(int x, int y, const char *s, color_t fg, uint8_t alpha)
{
    draw_aa_run(&font_aa_ui_bold, x, y, s, 0, false, fg, (unsigned)alpha + (alpha >> 7));
}

void gfx_text_mono(int x, int y, const char *s, color_t fg)
{
    draw_aa_run(&font_aa_mono, x, y, s, 0, false, fg, 256u);
}

int gfx_text_width(const char *s)
{
    return measure_aa_run(&font_aa_ui, s, 0, false);
}

int gfx_text_width_n(const char *s, size_t n)
{
    return measure_aa_run(&font_aa_ui, s, n, true);
}

int gfx_text_bold_width(const char *s)
{
    return measure_aa_run(&font_aa_ui_bold, s, 0, false);
}
