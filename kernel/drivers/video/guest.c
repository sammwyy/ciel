/* Primary virtual display only. The host supplies dimensions, never a
 * framebuffer address, pitch, or allocation size. */
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/gfx/graphics.h>
#include "vmware.h"

enum { GUEST_INFO = 50, GET_DISPLAY = 54, GUEST_CAPS = 55, DISPLAY_CHANGE = 4, GRAPHICS = 4 };
static uint16_t vmmdev;

/* VMMDev uses a synchronous, physically addressed request. The kernel is
 * identity mapped; keep the whole packet within one page. */
static struct {
    uint32_t size, version, type;
    int32_t result;
    uint32_t reserved, requestor, args[5];
} packet __attribute__((aligned(64)));

static bool request(unsigned type, unsigned words)
{
    packet.size = 24 + 4 * words;
    packet.version = 0x10001;
    packet.type = type;
    packet.result = -1;
    packet.requestor = 1;
    __asm__ volatile("" ::: "memory");
    outl(vmmdev, (uintptr_t)&packet);
    __asm__ volatile("" ::: "memory");
    return packet.result >= 0;
}

static bool vbox_hint(unsigned *width, unsigned *height)
{
    packet.args[3] = DISPLAY_CHANGE;
    if (!request(GET_DISPLAY, 5) || packet.args[4])
        return false;
    *width = packet.args[0];
    *height = packet.args[1];
    return *width && *height;
}

display_hint_fn guest_display_init(void)
{
    if (!arch_is_vm())
        return NULL;
    bool svga = false;
    /* VMSVGA uses the VMware PCI ID too. Prefer the VirtualBox guest
     * device regardless of which adapter drives the screen. */
    for (size_t i = 0; i < device_count(); i++) {
        kernel_device_t *dev = device_at(i);
        if (dev->bus != DEVICE_BUS_PCI)
            continue;
        const pci_device_t *pci = dev->bus_data;
        if (pci->vendor_id == 0x15ad && pci->device_id == 0x0405)
            svga = true;
        if (pci->vendor_id != 0x80ee || pci->device_id != 0xcafe)
            continue;
        vmmdev = pci_io_bar(pci, 0, 4);
        if (!vmmdev)
            return NULL;
        packet.args[0] = 0x10004;
        packet.args[1] = 0; /* Other OS */
        if (!request(GUEST_INFO, 2))
            return NULL;
        packet.args[0] = GRAPHICS;
        if (!request(GUEST_CAPS, 1))
            return NULL;
        klog("[gfx ] VirtualBox window hints enabled\n");
        return vbox_hint;
    }
    return svga ? vmware_display_init() : NULL;
}
