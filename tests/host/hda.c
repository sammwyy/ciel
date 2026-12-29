/* An analog pin behind a selector, with an HDMI pin earlier in the graph. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void hda_fetch_command(void);
#include "../../kernel/drivers/audio/hda.c"

static uint32_t regs[4096], pages[9 * 1024] __attribute__((aligned(4096)));
static unsigned commands, pin_control, stream_format, selector, released;
static bool timeout, headphones, cycle, digital_only;
static cyclic_output_t output;

static unsigned answer(unsigned node, unsigned op)
{
    if (!node && op == 0xf0004)
        return 0x10001;
    if (node == 1)
        return op == 0xf0005 ? 1 : op == 0xf0004 ? 0x20004 : 0;
    if (op == 0xf0009) {
        if (node == 2 || node == 3)
            return 4 << 20;
        return node == 4 ? 3 << 20 : 1;
    }
    if (op == 0xf000c)
        return node == 2 || digital_only ? 0x90 : 0x18;
    if (op == 0xf1c00) {
        assert(node == 3);
        return (headphones ? 2 : 1) << 20;
    }
    if (op == 0xf000e)
        return node == 3 ? 1 : 2;
    if (op == 0xf0200)
        return node == 3 ? 4 : 0;
    if (op == 0xf0201)
        return cycle ? 3 : 5;
    if ((op >> 8) == 0x701 && node == 4)
        selector = op & 255;
    if ((op >> 8) == 0x707 && node == 3)
        pin_control = op & 255;
    if ((op >> 16) == 2 && node == 5)
        stream_format = op & 65535;
    return 0;
}

static void hda_fetch_command(void)
{
    assert(REG8(0x4c) == 2 && REG8(0x5c) == 3);
    unsigned idx = REG16(0x48);
    assert(idx == (++commands % 16));
    unsigned cmd = pages[idx];
    assert((cmd >> 28) == 1);
    if (timeout)
        return;
    unsigned response = (REG16(0x58) + 1) % 16;
    pages[256 + 2 * response] = answer((cmd >> 20) & 255, cmd & 0xfffff);
    pages[257 + 2 * response] = 1;
    REG16(0x58) = response;
}

void klog(const char *fmt, ...) {}
void timer_sleep(uint32_t ms) {}
bool driver_register(kernel_driver_t *d) { return false; }
bool audio_attach_cyclic(kernel_device_t *d, cyclic_init_t fn) { return fn(d, &output); }
bool pci_enable_bus_master(const pci_device_t *p) { return true; }
volatile void *pci_mmio(const pci_device_t *p, unsigned bar, size_t n)
{
    assert(bar == 0 && n == sizeof(regs));
    base = (void *)regs;
    commands = pin_control = stream_format = selector = 0;
    REG16(0) = 0x1200;
    REG16(14) = 2;
    REG8(0x4e) = REG8(0x5e) = 0x20;
    return regs;
}
bool dma_alloc(dma_buffer_t *d, size_t n)
{
    assert(n == sizeof(pages) && !d->virt);
    *d = (dma_buffer_t){.virt = pages, .phys = (uintptr_t)pages, .size = n};
    return true;
}
void dma_zero(dma_buffer_t *d) { memset(d->virt, 0, d->size); }
void dma_free(dma_buffer_t *d)
{
    assert(!REG8(0x4c) && !REG8(0x5c) && d->virt == pages);
    *d = (dma_buffer_t){0};
    released++;
}

int main(void)
{
    pci_device_t p = {.class_code = 4, .subclass = 3, .vendor_id = 0x1002, .device_id = 0x4383};
    kernel_device_t d = {.bus = DEVICE_BUS_PCI, .bus_data = &p};
    assert(driver.match(&d));
    timeout = true;
    assert(!probe(&d) && commands == 1 && released == 1);
    timeout = false;
    digital_only = true;
    assert(!probe(&d) && !pin_control && released == 2);
    digital_only = false;
    cycle = true;
    assert(!probe(&d) && !pin_control && released == 3);
    cycle = false;
    const unsigned ids[][2] = {{0x1002, 0x4383}, {0x1002, 0x437b}, {0x1022, 0x780d}, {0x15ad, 0x1977}};
    for (unsigned i = 0; i < 4; i++) {
        p.vendor_id = ids[i][0];
        p.device_id = ids[i][1];
        headphones = i & 1;
        assert(driver.match(&d) && probe(&d) && commands > 16);
        assert(pin_control == (headphones ? 0xc0 : 0x40) && selector == 1);
        assert(stream_format == 0x11 && output.rate == 48000 && output.prepare());
        assert(REG32(0xc8) == 32768 && REG16(0xcc) == 7 && REG16(0xd2) == 0x11);
        output.run(true);
        for (unsigned j = 0; j < 8; j++) {
            uint32_t *entry = pages + 768 + 4 * j;
            assert(entry[0] == (uint32_t)(uintptr_t)(pages + (j + 1) * 1024));
            assert(!entry[1] && entry[2] == 4096 && entry[3] == 1);
            REG32(0xc4) = j * 4096;
            assert(REG8(0xc0) == 2 && output.position() == j);
        }
        output.run(false);
        assert(!REG8(0xc0));
        REG8(0x4c) = REG8(0x5c) = 0;
        dma_free(&memory);
    }
    puts("HDA: analog speaker/headphone routes, HDMI skip, CORB wrap, BDL and timeout: OK");
}
