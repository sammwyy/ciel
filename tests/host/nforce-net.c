#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static void io_wait(void) {}
#include "../../kernel/drivers/net/nforce-net.c"

static uint32_t mmio[1024] __attribute__((aligned(4096)));
static uint16_t copper[32] = {
    [0] = 0x1000, [1] = 0x7924, [2] = 0x0141, [3] = 0x0cc2,
    [4] = 0x1e1, [5] = 0x101, [9] = 0x200, [10] = 0x800
};
static unsigned command, ticks, resets, kicks, version;
static bool stuck, no_memory, deny;
static const ethernet_backend_t *active;

static unsigned read_reg(unsigned offset)
{
    assert((command & 2) && offset < 4096 && !(offset & 3));
    return mmio[offset / 4];
}

static void write_reg(unsigned offset, unsigned value)
{
    assert((command & 2) && offset < 4096 && !(offset & 3));
    if (offset == 0x180 || !offset) {
        mmio[offset / 4] &= ~value;
        return;
    }
    if (offset == 0x190) {
        assert(value < 1024);
        if ((value >> 5) == 3)
            mmio[0x194 / 4] = copper[value & 31];
        else
            mmio[0x180 / 4] |= 1;
        if (stuck)
            value |= 0x8000;
    }
    if (offset == 0x144) {
        assert((value & ~31u) == (version == 3 ? 0xc02200 : 0x2100));
        if (value & 16) {
            assert(!read_reg(0x84) && !read_reg(0x94));
            resets++;
        }
        if (value & 1) {
            assert((command & 4) && read_reg(0x84) == 1);
            kicks++;
        }
    }
    mmio[offset / 4] = value;
}

uint64_t timer_ticks(void) { return ticks; }
void timer_sleep(uint32_t ms) { ticks += ms; }
void klog(const char *fmt, ...) {}
bool driver_register(kernel_driver_t *d) { abort(); }
bool wifi_present(void) { return false; }
bool ethernet_available(void) { return active != NULL; }
void ethernet_attach(const ethernet_backend_t *b) { active = b; }
volatile void *pci_mmio(const pci_device_t *p, unsigned bar, size_t size)
{
    assert(!bar && size == 4096);
    command |= 2;
    return mmio;
}
bool pci_enable_bus_master(const pci_device_t *p)
{
    assert(memory.virt);
    if (!deny)
        command |= 4;
    return !deny;
}
uint16_t pci_config_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t off) { return command; }
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t off, uint16_t v)
{
    assert(off == 4);
    command = v;
}
bool dma_alloc(dma_buffer_t *m, size_t n)
{
    if (no_memory)
        return false;
    assert(!m->virt && n <= 24576);
    *m = (dma_buffer_t){.virt = malloc(n), .phys = 0x300000, .size = n};
    return true;
}
void dma_zero(dma_buffer_t *m) { memset(m->virt, 0, m->size); }
void dma_free(dma_buffer_t *m)
{
    assert(!command && !active);
    free(m->virt);
    *m = (dma_buffer_t){0};
}

static void exercise(void)
{
    bool wide = version == 3;
    pci_device_t p = {.class_code = 6, .subclass = 0x80, .vendor_id = 0x10de,
                      .device_id = wide ? 0x0057 : 0x00df};
    kernel_device_t dev = {.bus_data = &p};
    assert(!driver.match(&dev));
    p.revision = wide ? 0xa3 : 0xa2;
    assert(driver.match(&dev));
    memset(mmio, 0, sizeof(mmio));
    assert(!probe(&dev) && !command);
    unsigned a = wide ? 0x33221102 : 0x22334455;
    unsigned b = wide ? 0x5544 : 0x0211;
    mmio[0xa8 / 4] = a;
    mmio[0xac / 4] = b;
    mmio[0x10c / 4] = wide ? 0x8000 : 0;
    mmio[0xc0 / 4] = 0x10000000;
    mmio[0x98 / 4] = 1;
    assert(!probe(&dev) && !memory.virt && !command);
    mmio[0x98 / 4] = 0;
    stuck = true;
    assert(!probe(&dev) && !memory.virt && !command);
    stuck = false;
    mmio[0x190 / 4] = 0;
    no_memory = true;
    assert(!probe(&dev) && !command);
    no_memory = false;
    assert(!probe(&dev) && !memory.virt && !active && !command);
    assert(mmio[0xa8 / 4] == a && mmio[0xac / 4] == b);
    mmio[0x130 / 4] = 0x80000000;
    deny = true;
    assert(!probe(&dev) && !memory.virt && !command);
    deny = false;
    assert(probe(&dev) && active && command == 6);
    assert(!memcmp(active->mac(), "\x02\x11\x22\x33\x44\x55", 6));
    assert(read_reg(0x110) == 0x10032 && read_reg(0x188) == 0x03140000);
    assert(read_reg(0x104) == 0x300000 && read_reg(0x108) == 0x007f003f);
    assert(read_reg(0x100) == (wide ? 0x300800 : 0x300400));
    unsigned stride = wide ? 4 : 2;
    uint32_t *table = memory.virt;
    uint8_t frame[64] = {1};
    for (unsigned i = 0; i < 136; i++) {
        uint32_t *r = table + (i % 128) * stride;
        assert(r[wide] == 0x301000 + (i % 8) * 1536 && r[stride-1] == 0x80000600);
        if (wide)
            assert(!r[0] && !r[2]);
        memset((uint8_t *)memory.virt + (r[wide] - memory.phys), i, 64);
        r[stride-1] = i == 0 ? 0x60400040 : i == 1 ? 0x20000600 : 0x20000040;
        assert(active->receive(frame, 64) == (i < 2 ? 0 : 64));
        if (i >= 2)
            assert(frame[63] == i);
    }
    kicks = 0;
    for (unsigned i = 0; i < 68; i++) {
        uint32_t *t = table + (128 + i % 64) * stride;
        assert(active->send(frame, 42));
        assert(t[wide] == 0x304000 + (i % 4) * 1536 && t[stride-1] == 0xa000003b);
        if (i % 4 == 3) {
            assert(!active->send(frame, 42));
            for (unsigned j = 0; j < 4; j++)
                table[(129 + i % 64 - j) * stride - 1] = 0;
        }
    }
    assert(kicks == 68);
    copper[1] &= ~4;
    ticks += 2500;
    unsigned before = resets;
    assert(!active->send(frame, 64) && resets == before && !read_reg(0x84));
    copper[1] |= 4;
    copper[10] = 0;
    ticks += 500;
    assert(active->send(frame, 64) && read_reg(0x110) == 0x10064);
    ticks += 2500;
    assert(active->send(frame, 64) && resets == before + 1);
    table[129 * stride - 1] = 0x6000003f;
    assert(!active->send(frame, 64));
    ticks += 500;
    assert(active->send(frame, 64) && resets == before + 2);
    copper[10] = 0x800;
    driver.remove(&dev);
    assert(!active && !memory.virt && !command);
    assert(mmio[0xa8 / 4] == a && mmio[0xac / 4] == b);
}

int main(void)
{
    for (version = 2; version <= 3; version++)
        exercise();
    puts("CK8S/CK804: MAC order, PHY, v2/v3 DMA wrap, link, timeout and removal: OK");
}
