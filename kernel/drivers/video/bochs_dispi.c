/* VGA graphics mode setting.
 *
 * QEMU's standard VGA adapter (and Bochs, and VirtualBox) implement the
 * "DISPI" register interface: an index/data port pair that programs the
 * resolution and colour depth of a linear framebuffer without needing to
 * return to real mode for a BIOS call.  That makes it exactly what a
 * 32-bit protected mode kernel needs.
 *
 * The framebuffer address itself is read from BAR0 of the PCI display
 * device, so we do not have to hardcode QEMU's 0xFD000000.
 */

#include "bochs_dispi.h"
#include <ciel/gfx/dispi.h>
#include <ciel/device/driver.h>
#include <ciel/gfx/graphics.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include <ciel/device/pci.h>

static void dispi_write(uint16_t index, uint16_t value)
{
    outw(VBE_DISPI_IOPORT_INDEX, index);
    outw(VBE_DISPI_IOPORT_DATA, value);
}

static uint16_t dispi_read(uint16_t index)
{
    outw(VBE_DISPI_IOPORT_INDEX, index);
    return inw(VBE_DISPI_IOPORT_DATA);
}

static uint32_t vram_bytes;
static uintptr_t vbox_base;
static display_driver_t driver;
static const display_updates_t *updates;

bool dispi_attach(const pci_device_t *pci, const display_scanout_t *(*probe)(const pci_device_t *),
                  const display_updates_t *ops)
{
    pci_device_t primary;
    if (driver.scanout || updates || !pci_find_class(3, 0, 0, &primary) ||
        primary.bus != pci->bus || primary.slot != pci->slot || primary.func != pci->func)
        return false;
    if (probe)
        driver.scanout = probe(pci);
    else
        updates = ops;
    return driver.scanout || updates;
}

static bool bochs_dispi_probe(uintptr_t *address)
{
    pci_device_t dev;
    if (!pci_find_class(0x03, 0x00, 0, &dev)) { /* VGA compatible controller */
        klog("[dispi] no PCI display adapter found\n");
        return false;
    }

    bool virtio = dev.vendor_id == 0x1af4 && dev.device_id == 0x1050;
    /* Only primary QXL exposes the VGA aperture and VBE registers. Keep
     * firmware geometry at boot and stay out of the SPICE command RAM. */
    bool qxl = dev.vendor_id == 0x1b36 && dev.device_id == 0x0100;
    if (!virtio && !qxl && !(dev.vendor_id == 0x1234 && dev.device_id == 0x1111) &&
        !(dev.vendor_id == 0x80ee && dev.device_id == 0xbeef))
        return false;
    uint16_t id = dispi_read(VBE_DISPI_INDEX_ID);
    if (id < VBE_DISPI_ID0 || id > VBE_DISPI_ID5) {
        klog("[dispi] no Bochs/QEMU DISPI interface (id=0x%04x)\n", id);
        return false;
    }

    if (dev.vendor_id == 0x80ee) {
        /* On legacy VBox DISPI, 16-bit index 0x0a counts monitors.
         * A 32-bit data port read returns VRAM in bytes instead. */
        vram_bytes = inl(VBE_DISPI_IOPORT_DATA);
        if (!vram_bytes || vram_bytes == UINT32_MAX)
            return false;
    } else {
        vram_bytes = (uint32_t)dispi_read(VBE_DISPI_INDEX_VIDEO_MEMORY_64K) << 16;
        if (qxl && (!vram_bytes || vram_bytes == 0xffff0000u))
            return false;
        if (!vram_bytes || vram_bytes == 0xffff0000u)
            vram_bytes = 4 * 1024 * 1024; /* legacy DISPI, no size register */
    }
    uintptr_t lfb = (uintptr_t)pci_mmio(&dev, 0, MIN(vram_bytes, 4096u * 4096u * 4));
    if (!lfb) {
        klog("[dispi] invalid framebuffer BAR\n");
        return false;
    }

    *address = lfb;
    driver.virtual_modes = true;
    driver.vram_kib = vram_bytes / 1024u;
    if (qxl)
        driver.name = "QXL VGA";
    if (dev.vendor_id == 0x80ee) {
        dispi_write(VBE_DISPI_INDEX_ID, 0xbe01);
        if (dispi_read(VBE_DISPI_INDEX_ID) == 0xbe01)
            vbox_base = lfb;
        dispi_write(VBE_DISPI_INDEX_ID, id);
    }
    klog("[dispi] DISPI 0x%04x on %04x:%04x, framebuffer at 0x%08x, %u KiB VRAM\n",
         id, dev.vendor_id, dev.device_id, lfb, vram_bytes / 1024);
    return true;
}

static bool supports(uint16_t width, uint16_t height, uint16_t bpp)
{
    return (!(width & 7) || (vbox_base && bpp == 32)) && (bpp == 16 || bpp == 32) &&
           (uint32_t)width * height <= vram_bytes / (bpp / 8);
}

static void stop_updates(void)
{
    if (updates)
        updates->stop();
    driver.name = "DISPI";
    driver.update = NULL;
    driver.stop_updates = NULL;
}

static void update(const rect_t *areas, size_t count)
{
    if (!updates->update(areas, count))
        stop_updates();
}

static bool notify_mode(unsigned w, unsigned h, unsigned pitch, unsigned bpp)
{
    if (!vbox_base || !updates || !updates->start(vbox_base, vram_bytes, w, h, pitch, bpp))
        return false;
    driver.name = "VirtualBox VBVA";
    driver.update = update;
    driver.stop_updates = stop_updates;
    return true;
}

static bool adopt(const boot_framebuffer_t *mode)
{
    return notify_mode(mode->width, mode->height, mode->pitch, mode->bpp);
}

static bool bochs_dispi_set_mode(uint16_t width, uint16_t height, uint16_t bpp,
                                 unsigned *pitch)
{
    if (!supports(width, height, bpp))
        return false;
    if (updates)
        stop_updates();
    dispi_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
    dispi_write(VBE_DISPI_INDEX_XRES, width);
    dispi_write(VBE_DISPI_INDEX_YRES, height);
    dispi_write(VBE_DISPI_INDEX_BPP, bpp);
    dispi_write(VBE_DISPI_INDEX_VIRT_WIDTH, width);
    dispi_write(VBE_DISPI_INDEX_VIRT_HEIGHT, height);
    dispi_write(VBE_DISPI_INDEX_X_OFFSET, 0);
    dispi_write(VBE_DISPI_INDEX_Y_OFFSET, 0);
    dispi_write(VBE_DISPI_INDEX_BANK, 0);
    dispi_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_ENABLED | VBE_DISPI_LFB);

    /* Verify the adapter accepted the mode rather than trusting it. */
    uint16_t got_w  = dispi_read(VBE_DISPI_INDEX_XRES);
    uint16_t got_h  = dispi_read(VBE_DISPI_INDEX_YRES);
    uint16_t got_b  = dispi_read(VBE_DISPI_INDEX_BPP);
    uint16_t enable = dispi_read(VBE_DISPI_INDEX_ENABLE);

    if (got_w != width || got_h != height || got_b != bpp ||
        !(enable & VBE_DISPI_ENABLED)) {
        klog("[dispi] mode %ux%ux%u rejected (got %ux%ux%u enable=0x%04x)\n",
             width, height, bpp, got_w, got_h, got_b, enable);
        return false;
    }
    klog("[dispi] mode set to %ux%ux%u linear\n", width, height, bpp);
    *pitch = width * (bpp / 8);
    notify_mode(width, height, *pitch, bpp);
    return true;
}

static void bochs_dispi_disable(void)
{
    if (updates)
        stop_updates();
    dispi_write(VBE_DISPI_INDEX_ENABLE, VBE_DISPI_DISABLED);
}

static void register_dispi(void)
{
    driver = (display_driver_t){
        .name = "DISPI",
        .probe = bochs_dispi_probe, .supports = supports, .set_mode = bochs_dispi_set_mode,
        .disable = bochs_dispi_disable, .adopt = adopt
    };
    gfx_register_display(&driver);
}
INITCALL(INIT_DRIVERS, register_dispi);
