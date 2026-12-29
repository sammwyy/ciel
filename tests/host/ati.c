/* Small local-VRAM engine. Decode the two pitch encodings independently
 * and walk pixels in command order so overlapping copies test direction. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../kernel/drivers/video/ati.c"

static uint32_t mmio[4096] __attribute__((aligned(16384)));
static uint32_t vram[800 * 600];
static boot_framebuffer_t vbe = {.address = 0xe0000000, .width = 800, .height = 600,
                                 .bpp = 32, .pitch = 3200};
static unsigned submitted, dirty;
static bool stuck, ignore_copy;
static const display_driver_t *active;
ciel_scanout_stats_t scanout_stats;

bool driver_register(kernel_driver_t *d) { abort(); }
void klog(const char *format, ...) {}
void gfx_register_display(const display_driver_t *d) { active = d; }
const boot_framebuffer_t *gfx_firmware_mode(void) { return &vbe; }
void gfx_mark_all_dirty(void) { dirty++; }
uint32_t pci_bar(const pci_device_t *dev, int bar) { assert(bar == 0); return 0xe0000000; }
volatile void *pci_mmio(const pci_device_t *dev, unsigned bar, size_t size)
{
    if (bar == 2 && size == sizeof(mmio))
        return mmio;
    assert(!bar && size == sizeof(vram));
    return vram;
}

static uint32_t read_reg(unsigned reg)
{
    assert(reg < sizeof(mmio) && !(reg & 3));
    return mmio[reg / 4];
}

static void write_reg(unsigned reg, uint32_t value)
{
    assert(reg < sizeof(mmio) && !(reg & 3));
#ifdef CIEL_RADEON
    if (reg == 0x1714) {
        assert(value == 5);
#else
    if (reg == 0x184) {
        assert(value == 0xff);
#endif
        mmio[reg / 4] = stuck ? 0x80000000 : 0;
        return;
    }
    assert(reg >= 0x1400 && reg <= 0x16e8);
    mmio[reg / 4] = value;
    if (reg != 0x143c)
        return;
    submitted++;
    unsigned layout = read_reg(0x142c);
#ifdef CIEL_RADEON
    assert(layout == 50u << 22);
#else
    assert(layout == 100u << 21);
#endif
    unsigned rop = (read_reg(0x146c) >> 16) & 255;
    assert(rop == 0xf0 || (rop == 0xcc && read_reg(0x1428) == layout));
    if (ignore_copy && rop == 0xcc)
        return;
    int from = read_reg(0x1434), to = read_reg(0x1438);
    int src = (from >> 16) * 800 + (from & 65535);
    int dst = (to >> 16) * 800 + (to & 65535);
    for (unsigned y = 0; y < value >> 16; y++)
        for (unsigned x = 0; x < (value & 65535); x++) {
            int step = (int)y * ((read_reg(0x16c0) & 2) ? 800 : -800) +
                       (int)x * ((read_reg(0x16c0) & 1) ? 1 : -1);
            vram[dst + step] = rop == 0xcc ? vram[src + step] : read_reg(0x147c);
        }
}

int main(void)
{
    pci_device_t p = {.vendor_id = 0x1002, .device_id = DEVICE, .class_code = 3, .command = 2};
    kernel_device_t d = {.bus_data = &p};
    assert(driver.match(&d));
    p.revision = 1;
    assert(!driver.match(&d));
    p.revision = 0;
    mmio[0x50 / 4] = 0x03000600;
    mmio[0x100 / 4] = vbe.address;
    mmio[0x200 / 4] = 99 << 16;
    mmio[0x208 / 4] = 599 << 16;
    mmio[0x22c / 4] = 100;
    assert(!bind(&d));
    mmio[0xf8 / 4] = 16 << 20;
    assert(!bind(&d)); /* FIFO not ready */
    mmio[STATUS / 4] = 64;
    mmio[0x224 / 4] = 4096;
    assert(!bind(&d) && !submitted);
    mmio[0x224 / 4] = 0;
    vram[0] = 31;
    vram[801] = 27;
    ignore_copy = true;
    assert(!bind(&d) && !active && vram[0] == 31 && vram[801] == 27);
    ignore_copy = false;
    assert(bind(&d) && active && vram[0] == 31 && vram[801] == 27);
    rect_t src = {0, 0, 5, 3}, dst = {1, 1, 5, 3};
    for (unsigned i = 0; i < 3200; i++)
        vram[i] = i;
    assert(active->accel(dst, &src, 0) && vram[2405] == 1604);
    assert(active->accel(src, &dst, 0) && vram[0] == 0 && vram[1604] == 1604);
    unsigned before = submitted;
    dst.x = 796;
    assert(!active->accel(dst, &src, 0) && submitted == before);
    stuck = true;
    assert(!active->accel(src, NULL, 0x234567) && !active->accel && dirty == 1);
    assert(scanout_stats.fallbacks == 1);
    puts(NAME ": VBE gates, stride, reversible probe, overlap and timeout fallback: OK");
}
