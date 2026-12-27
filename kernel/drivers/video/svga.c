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
    CAP_FILL = 1, CAP_COPY = 2,
    CAP_TRACES = 0x00200000, CAP_EXTENDED_FIFO = 0x8000,
    FIFO_SIZE = 65536
};

static uint16_t io;
static uintptr_t base;
static unsigned max_width, max_height, memory;
static volatile uint32_t *fifo;
static bool online, retry_full;
static unsigned accel_caps;
static uint32_t svga_copies, svga_fills;
static display_driver_t driver;

static bool accel(rect_t dst, const rect_t *src, color_t color);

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
    if (fifo && online)
        write_reg(CONFIG_DONE, 0);
    write_reg(ENABLE, 0);
    online = false;
    driver.accel = NULL;
}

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
        write_reg(TRACES, 1);
    }
    online = true;
    if (accel_caps)
        driver.accel = accel;
    return true;
}

static void update(const rect_t *areas, size_t count)
{
    if (!fifo || !online)
        return;
    /* The pixels are already in VRAM. If the ring is congested, notify
     * the device with one full refresh instead of dropping some rectangles. */
    if (retry_full || !svga_fifo_updates(fifo, FIFO_SIZE, areas, count)) {
        rect_t full = rect_make(0, 0, gfx_width(), gfx_height());
        retry_full = !svga_fifo_updates(fifo, FIFO_SIZE, &full, 1);
    }
    write_reg(SYNC, 1);
}

static bool adopt(const boot_framebuffer_t *mode)
{
    /* Only take over matching linear 32-bit legacy modes. Disabling SVGA
     * returns the device to the underlying firmware VGA mode. */
    if (!accel_caps || mode->bpp != 32 || mode->pitch != mode->width * 4 ||
        !supports(mode->width, mode->height, 32))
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
    return pci->vendor_id == 0x15ad && pci->device_id == 0x0405 &&
           pci->class_code == 3 && pci->subclass == 0;
}

static bool bind(kernel_device_t *dev)
{
    driver = (display_driver_t){
        .probe = probe, .supports = supports, .set_mode = set_mode,
        .disable = disable, .update = update, .adopt = adopt
    };
    const pci_device_t *pci = dev->bus_data;
    if (base || !(io = pci_io_bar(pci, 0, 16)))
        return false;
    write_reg(ID, 0x90000002);
    if (read_reg(ID) != 0x90000002)
        return false;
    unsigned caps = read_reg(CAPS);
    max_width = read_reg(MAX_WIDTH);
    max_height = read_reg(MAX_HEIGHT);
    unsigned vram = read_reg(VRAM);
    if (vram < 2 * 1024 * 1024 || vram == UINT32_MAX)
        return false;
    /* Traces cover the first 16 MiB. Keep the extra ULM mapping page
     * inside VRAM even for a manually selected display mode. */
    memory = MIN(vram - PAGE_SIZE, 16u * 1024 * 1024);
    if (!(caps & CAP_TRACES)) {
        if ((caps & CAP_EXTENDED_FIFO) || read_reg(FIFO_BYTES) < FIFO_SIZE)
            return false;
        fifo = pci_mmio(pci, 2, FIFO_SIZE);
        if (!fifo)
            return false;
        accel_caps = caps & (CAP_COPY | CAP_FILL);
    }
    base = (uintptr_t)pci_mmio(pci, 1, memory);
    if (!base)
        return false;
    klog("[svga] SVGA II %ux%u maximum, %u KiB VRAM, %s\n",
         max_width, max_height, vram / 1024, fifo ? "FIFO" : "traces");
    if (accel_caps)
        klog("[svga] legacy 2D:%s%s\n", accel_caps & CAP_COPY ? " copy" : "",
             accel_caps & CAP_FILL ? " fill" : "");
    gfx_register_display(&driver);
    return true;
}

static kernel_driver_t svga_driver = {
    .name = "svga-ii", .bus = DEVICE_BUS_PCI, .match = match, .probe = bind
};
REGISTER_DRIVER(svga_driver);
