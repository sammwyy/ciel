/* Exercise the two incompatible playback engines without touching host I/O. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static uint8_t regs[256];
static uint16_t link, command, mixer[128];
static bool busy, ready, stuck;
static unsigned elapsed;
static void io_wait(void) {}
static void outb(uint16_t port, uint8_t v)
{
    assert(port >= 0x800 && port < 0x900);
    if (port == 0x801) {
        if (v & 0x40)
            regs[0] = 0;
        if (v & 0x80)
            regs[0] = 0x80;
    }
    if (port != 0x800)
        regs[port - 0x800] = v;
}
static uint8_t inb(uint16_t port) { assert(port == 0x800); return stuck ? 128 : regs[0]; }
static void outw(uint16_t port, uint16_t v)
{
    assert(port == 0x802);
    memcpy(regs + 2, &v, 2);
}
static void outl(uint16_t port, uint32_t v)
{
    assert(port >= 0x800 && port <= 0x8fc);
    if (port == 0x880) {
        unsigned index = (v >> 16) & 127;
        if (v & 0x800000) {
            assert(index == 0x26);
            v = 0x02260002;
        } else
            mixer[index] = v;
    }
    memcpy(regs + port - 0x800, &v, 4);
}
static uint32_t inl(uint16_t port)
{
    uint32_t v;
    assert(port >= 0x800 && port <= 0x8fc);
    memcpy(&v, regs + port - 0x800, 4);
    return busy && port == 0x880 ? 0x1000000 : v;
}

#include "../../kernel/drivers/audio/ac97-via.c"

static cyclic_output_t output;
bool audio_attach_cyclic(kernel_device_t *d, cyclic_init_t fn) { return fn(d, &output); }
bool driver_register(kernel_driver_t *d) { abort(); }
void timer_sleep(uint32_t ms) { elapsed += ms; }
void klog(const char *fmt, ...) {}
uint16_t pci_io_bar(const pci_device_t *p, unsigned bar, size_t n)
{
    assert(!bar && n == 256);
    command |= 1;
    return 0x800;
}
uint8_t pci_config_read8(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    assert(off == 0x40);
    return ready;
}
uint16_t pci_config_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    assert(off == 0x40);
    return link;
}
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t off, uint16_t v)
{
    if (off == 4)
        command = v;
    else {
        assert(off == 0x40);
        link = v;
    }
}
bool pci_enable_bus_master(const pci_device_t *p) { command |= 4; return true; }
bool dma_alloc(dma_buffer_t *m, size_t n)
{
    assert(!m->virt);
    *m = (dma_buffer_t){.virt = malloc(n), .phys = 0x120000, .size = n};
    return m->virt != NULL;
}
void dma_zero(dma_buffer_t *m) { memset(m->virt, 0, m->size); }
void dma_free(dma_buffer_t *m) { free(m->virt); *m = (dma_buffer_t){0}; }

int main(void)
{
    pci_device_t p = {.vendor_id = 0x1106, .device_id = 0x3059, .func = 5,
                      .revision = 0x40, .class_code = 4, .subclass = 1};
    kernel_device_t d = {.bus_data = &p};
    assert(!driver.match(&d)); /* VT8233A does not have DXS0 */
    p.revision = 0x50;
    assert(!probe(&d) && elapsed == 500 && !link && !command);
    ready = stuck = true;
    assert(!probe(&d) && !memory.virt && !link && !command);
    stuck = false;
    busy = true;
    assert(!probe(&d) && !memory.virt && !link && !command);
    busy = false;
    for (int modern = 1; modern >= 0; modern--) {
        p.device_id = modern ? 0x3059 : 0x3058;
        assert(driver.match(&d) && probe(&d) && output.rate == 48000);
        assert(link == (modern ? 0xc000 : 0xc400) && mixer[0x18] == 0x0808);
        assert(output.prepare() && inl(0x804) == 0x120000);
        assert(modern ? inl(0x808) == 0xff3fffff : regs[2] == 0xf0);
        output.run(true);
        assert(regs[1] == (modern ? 0xa0 : 0x80));
        uint32_t *sgd = memory.virt;
        for (unsigned i = 0; i < 8; i++) {
            assert(sgd[2 * i] == 0x121000 + i * 4096);
            assert(sgd[2 * i + 1] == (i == 7 ? 0x80001000 : 4096));
            outl(modern ? 0x80c : 0x804, modern ? i << 24 : 0x120000 + 8 * ((i + 1) % 8));
            assert(output.position() == i);
        }
        output.run(false);
        assert(regs[1] & 8);
        output.run(true);
        assert(regs[1] == (modern ? 32 : 0));
        assert(output.prepare() && !regs[0]);
        dma_free(&memory);
    }
    puts("VIA AC97: SGD and DXS formats, period wrap, pause, timeout and rollback: OK");
}
