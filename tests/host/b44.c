/* Exercise the PCI client window and the MAC without host port access. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static void io_wait(void) {}
#include "../../kernel/drivers/net/b44.c"

static uint32_t mmio[2048], window = 0x18000000;
static uint16_t command, phy_regs[32] = {[0] = 0x1000, [1] = 0x24, [2] = 0x40,
                                        [3] = 0x61e1, [4] = 0x1e1, [5] = 0x101};
static unsigned ticks, resets, physical = 0x200000;
static bool stuck_cam, stuck_mii, fail_enable;
static const ethernet_backend_t *active;

static unsigned read_reg(unsigned off)
{
    assert(!(off & 3) && off < 4096);
    return mmio[off / 4];
}

static void write_reg(unsigned off, unsigned value)
{
    assert((command & 2) && off < 4096 && !(off & 3));
    switch (off) {
    case 0xf98:
        if (value == 0x30001)
            resets++;
        break;
    case 0x41c:
        mmio[off / 4] &= ~value;
        return;
    case 0x414:
        assert((value & 0xf0030000) == 0x60020000);
        assert(mmio[0x410 / 4] & 0x80);
        value |= ((value >> 23) & 31) == 1 ? phy_regs[(value >> 18) & 31] : 0xffff;
        if (!stuck_mii)
            mmio[0x41c / 4] |= 1;
        break;
    case 0x428:
        if (value == 8) {
            assert(!mmio[0x42c / 4] && !mmio[off / 4]);
            assert(mmio[0x420 / 4] == 0x18aabbcc && mmio[0x424 / 4] == 0x10010);
            value = stuck_cam ? 0x80000000u : 0;
        }
        break;
    case 0x42c:
        if (value == 2 || fail_enable)
            value = 0;
        break;
    case 0x200:
    case 0x210:
        if (!value) {
            mmio[0x20 / 4] = 0;
            mmio[(off + 12) / 4] = 0;
        }
        break;
    case 0x204:
    case 0x214:
        assert((command & 4) && (mmio[off / 4 - 1] & 1));
        assert((value & 0x40000fff) == 0x40000000);
        break;
    }
    mmio[off / 4] = value;
}

uint64_t timer_ticks(void) { return ticks; }
void timer_sleep(uint32_t ms) { ticks += ms; }
bool ethernet_available(void) { return active != NULL; }
bool wifi_present(void) { return false; }
void ethernet_attach(const ethernet_backend_t *b) { active = b; }
bool driver_register(kernel_driver_t *d) { abort(); }
void klog(const char *fmt, ...) {}
volatile void *pci_mmio(const pci_device_t *p, unsigned bar, size_t bytes)
{
    assert(!bar && bytes == sizeof(mmio));
    command |= 2;
    return mmio;
}
uint32_t pci_config_read32(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    assert(off == 0x80 || off == 0x88);
    return off == 0x80 ? window : 0;
}
uint16_t pci_config_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t off) { return command; }
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t off, uint16_t value)
{
    assert(off == 4);
    command = value;
}
bool pci_enable_bus_master(const pci_device_t *p) { command |= 4; return true; }
bool dma_alloc(dma_buffer_t *m, size_t n)
{
    assert(!m->virt && n <= 32768);
    *m = (dma_buffer_t){.virt = aligned_alloc(4096, n), .phys = physical, .size = n};
    return m->virt != NULL;
}
void dma_zero(dma_buffer_t *m) { memset(m->virt, 0, m->size); }
void dma_free(dma_buffer_t *m)
{
    assert(!(command & 4));
    free(m->virt);
    *m = (dma_buffer_t){0};
}

int main(void)
{
    pci_device_t p = {.vendor_id = 0x14e4, .device_id = 0x170c, .class_code = 2};
    kernel_device_t dev = {.bus_data = &p};
    assert(!driver.match(&dev));
    p.revision = 2;
    window += 8192;
    assert(driver.match(&dev) && !probe(&dev) && !command);
    window -= 8192;
    assert(!probe(&dev) && !command);
    mmio[0xffc / 4] = 0x42438067;
    mmio[0] = 0x400;
    mmio[0x1008 / 4] = 0x170c;
    assert(!probe(&dev) && !memory.virt);
    mmio[0x104c / 4] = 0x00100000;
    mmio[0x1050 / 4] = 0xbbcc18aa;
    physical = 0x40000000;
    assert(!probe(&dev) && !memory.virt && !resets);
    physical = 0x200000;
    stuck_mii = true;
    assert(!probe(&dev) && !command && !memory.virt);
    stuck_mii = false;
    stuck_cam = true;
    assert(!probe(&dev) && !command && !memory.virt);
    stuck_cam = false;
    fail_enable = true;
    assert(!probe(&dev) && !command && !memory.virt && !active);
    fail_enable = false;
    assert(probe(&dev) && active && active->available() && command == 6);
    assert(!memcmp(active->mac(), "\x00\x10\x18\xaa\xbb\xcc", 6));
    assert(read_reg(0x214) == 0x40200000 && read_reg(0x204) == 0x40201000);
    assert(read_reg(0x218) == 56 && read_reg(0x210) == 61 && read_reg(0x430) == 1);
    assert(rings->in[7].control == 0x10000800 && rings->in[0].address == 0x40201020);
    uint8_t frame[64] = {1};
    for (unsigned i = 0; i < 3; i++)
        assert(active->send(frame, 64));
    assert(!active->send(frame, 64) && read_reg(0x208) == 24);
    mmio[0x20c / 4] = 0x2008;
    assert(active->send(frame, 64) && !read_reg(0x208));
    assert(rings->out[3].control == 0xd0000040 && rings->output[3][0] == 1);
    for (unsigned i = 0; i < 12; i++) {
        unsigned slot = i % 8;
        uint8_t *packet = rings->input[slot];
        packet[0] = 68;
        packet[1] = i == 1 ? 8 : 0;
        packet[2] = i == 0 ? 2 : 0x40;
        memset(packet + 30, i, 64);
        mmio[0x21c / 4] = 0x2000 + ((i + 1) % 8) * 8;
        assert(active->receive(frame, 64) == (i < 2 ? 0 : 64));
        assert(!packet[0] && read_reg(0x218) == slot * 8);
        if (i >= 2)
            assert(frame[0] == i && frame[63] == i);
    }
    phy_regs[1] = 0;
    ticks += 1000;
    assert(!active->send(frame, 64));
    phy_regs[1] = 0x24;
    phy_regs[5] = 0x81;
    mmio[0x20 / 4] = 0x4000;
    mmio[0x21c / 4] = 0x13008;
    ticks += 1000;
    assert(active->send(frame, 64) && read_reg(0x218) == 56 && !read_reg(0x430));
    assert(!probe(&dev) && active);
    driver.remove(&dev);
    assert(!active && !memory.virt && !rings && !command);
    assert(!read_reg(0x200) && !read_reg(0x210) && !read_reg(0x42c));
    puts("BCM4401-B0: backplane, PHY, CAM, DMA wrap, bad frames, link recovery and rollback: OK");
}
