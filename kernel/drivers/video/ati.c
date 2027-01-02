/* Synchronous local-VRAM blits only. The BIOS owns timings, clocks and
 * scanout. The two generations use different pitch units and idle fences. */
#include <ciel/device/driver.h>
#include <ciel/gfx/graphics.h>

enum {
    CRTC = 0x50, MEMSIZE = 0xf8, APERTURE = 0x100, H_DISP = 0x200, V_DISP = 0x208,
    OFFSET = 0x224, OFFSET_CNTL = 0x228, PITCH = 0x22c,
    SRC_PITCH_OFFSET = 0x1428, DST_PITCH_OFFSET = 0x142c,
    SRC_Y_X = 0x1434, DST_Y_X = 0x1438, HEIGHT_WIDTH = 0x143c,
    MASTER = 0x146c, BRUSH = 0x147c, DIRECTION = 0x16c0, SCISSOR = 0x16e8,
    /* Explicit source/destination, 32 bpp, color source, no compare or mask. */
    CONTEXT = 0x70003603, PATCOPY = 0xf000d0, SRCCOPY = 0x2cc00f0,
    BUSY = 1u << 31, POLLS = 10000
};

#ifdef CIEL_RADEON
#define NAME "radeon"
enum { DEVICE = 0x5159, STATUS = 0xe40, CACHE = 0x1714, FLUSH = 5 };
#else
#define NAME "rage128"
enum { DEVICE = 0x5046, STATUS = 0x1740, CACHE = 0x184, FLUSH = 0xff };
#endif

static display_driver_t display;
static volatile uint32_t *regs;
static const boot_framebuffer_t *mode;
static unsigned layout;

#ifdef CIEL_HOST
static uint32_t read_reg(unsigned reg);
static void write_reg(unsigned reg, uint32_t value);
#else
static uint32_t read_reg(unsigned reg) { return regs[reg / 4]; }
static void write_reg(unsigned reg, uint32_t value) { regs[reg / 4] = value; }
#endif

static bool idle(void)
{
    for (unsigned i = 0; i < POLLS; i++) {
        unsigned state = read_reg(STATUS);
        if (!(state & BUSY) && (state & 0x7f) >= 64)
            return true;
    }
    return false;
}

static bool flush(void)
{
    if (!idle())
        return false;
    write_reg(CACHE, read_reg(CACHE) | FLUSH);
    for (unsigned i = 0; i < POLLS; i++)
        if (!(read_reg(CACHE) & BUSY))
            return true;
    return false;
}

static bool inside(rect_t r)
{
    return r.x >= 0 && r.y >= 0 && r.w > 0 && r.h > 0 &&
           r.x <= (int)mode->width - r.w && r.y <= (int)mode->height - r.h;
}

static unsigned origin(rect_t r, unsigned dir)
{
    unsigned x = r.x + ((dir & 1) ? 0 : r.w - 1);
    unsigned y = r.y + ((dir & 2) ? 0 : r.h - 1);
    return (y << 16) | x;
}

static bool blit(rect_t dst, const rect_t *src, color_t color)
{
    if (!inside(dst) || (src && (!inside(*src) || src->w != dst.w || src->h != dst.h)))
        return false;
    if (idle()) {
        unsigned dir = 3;
        if (src && dst.x > src->x)
            dir &= ~1u;
        if (src && dst.y > src->y)
            dir &= ~2u;
        write_reg(SCISSOR, (mode->height << 16) | mode->width);
        write_reg(MASTER, CONTEXT | (src ? SRCCOPY : PATCOPY));
        write_reg(DST_PITCH_OFFSET, layout);
        write_reg(DIRECTION, dir);
        if (src) {
            write_reg(SRC_PITCH_OFFSET, layout);
            write_reg(SRC_Y_X, origin(*src, dir));
        } else {
            write_reg(BRUSH, color);
        }
        write_reg(DST_Y_X, origin(dst, dir));
        write_reg(HEIGHT_WIDTH, (dst.h << 16) | dst.w);
        if (flush())
            return true;
    }
    if (display.accel) {
        display.accel = NULL;
        display.name = "VBE";
        scanout_stats.fallbacks++;
        gfx_mark_all_dirty();
        klog("[ati ] blit timeout, restoring from RAM\n");
    }
    return false;
}

static bool probe(uintptr_t *base)
{
    *base = mode->address;
    return true;
}

static bool match(const kernel_device_t *d)
{
    const pci_device_t *p = d->bus_data;
    return p->vendor_id == 0x1002 && p->device_id == DEVICE && !p->revision &&
           p->class_code == 3 && !p->subclass && !p->prog_if && !p->func &&
           !(p->header_type & 0x7f) && (p->command & 2);
}

static bool bind(kernel_device_t *d)
{
    const pci_device_t *p = d->bus_data;
    const boot_framebuffer_t *m = gfx_firmware_mode();
    if (mode || !m || m->bpp != 32 || m->pitch != m->width * 4 || (m->pitch & 63) ||
        m->pitch >= 16384 || pci_bar(p, 0) != m->address)
        return false;
    regs = pci_mmio(p, 2, 16384);
    if (!regs || ((uintptr_t)regs & 0x3fff))
        return false;
    unsigned bytes = read_reg(MEMSIZE);
    if (bytes < 4 * 1024 * 1024 || bytes > 128 * 1024 * 1024 || (bytes & (bytes - 1)) ||
        ((uintptr_t)regs < m->address + bytes && (uint64_t)(uintptr_t)regs + 16384 > m->address) ||
        m->height > bytes / m->pitch || read_reg(APERTURE) != m->address ||
        (read_reg(CRTC) & 0x03000703) != 0x03000600 || read_reg(OFFSET) || read_reg(OFFSET_CNTL) ||
        ((read_reg(H_DISP) >> 16) + 1) * 8 != m->width ||
        (read_reg(V_DISP) >> 16) + 1 != m->height || read_reg(PITCH) != m->width / 8)
        return false;
#ifdef CIEL_RADEON
    if (read_reg(0x148) & 0xffff) /* nonzero MC_FB_LOCATION needs rebasing */
        return false;
    layout = (m->pitch / 64) << 22;
#else
    layout = (m->width / 8) << 21;
#endif
    volatile uint32_t *fb = pci_mmio(p, 0, m->height * m->pitch);
    if (!fb || !flush())
        return false;
    /* Verify both operations and the row stride before publishing callbacks.
     * Restore the two sampled pixels even on partial completion. */
    mode = m;
    unsigned second = m->width + 1;
    uint32_t first = fb[0], last = fb[second];
    rect_t pixel = {0, 0, 1, 1};
    uint32_t sample = (first ^ 0x12ab34) & 0xffffff;
    if (sample == last)
        sample ^= 1;
    bool ok = blit(pixel, NULL, sample) && fb[0] == sample &&
              blit((rect_t){1, 1, 1, 1}, &pixel, 0) && fb[second] == sample;
    fb[0] = first;
    fb[second] = last;
    if (!ok) {
        mode = NULL;
        return false;
    }
    display = (display_driver_t){.name = NAME, .probe = probe, .accel = blit,
                                 .vram_kib = bytes / 1024u};
    gfx_register_display(&display);
    klog("[ati ] %s: %u KiB VRAM, verified VBE fill and copy\n", NAME, bytes / 1024);
    return true;
}

static kernel_driver_t driver = {
    .name = NAME, .bus = DEVICE_BUS_PCI, .match = match, .probe = bind
};
DEVICE_MODULE(driver, INIT_DRIVERS);
