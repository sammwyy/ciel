/* Exercise both Intel mobile transports with the same DMA and ring model. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIEL_IO_H
#define CIEL_MODULE
#include <ciel/types.h>
#ifndef CIEL_E1000E
static void outl(uint16_t port, uint32_t value);
#endif
#include "../../kernel/drivers/net/e1000.c"

static unsigned mmio[32768], pages, fail_at = 34, command, resets;
static bool bad_phy, stuck_rom;
static const ethernet_backend_t *active;
static pci_device_t pci = {.vendor_id = 0x8086, .class_code = 2};
static kernel_device_t dev = {.bus = DEVICE_BUS_PCI, .bus_data = &pci};

#ifndef CIEL_E1000E
static unsigned subsys, reset_port, checksum;
static bool selected;

uint32_t pci_config_read32(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    assert(off == 0x2c);
    return subsys;
}
uint16_t pci_io_bar(const pci_device_t *p, unsigned bar, size_t bytes)
{
    assert(bar == 2 && bytes == 64);
    command |= 1;
    return reset_port;
}
static void outl(uint16_t port, uint32_t value)
{
    assert((command & 3) == 3 && !mmio[0x100 / 4] && !(mmio[0x400 / 4] & 2));
    if (!selected)
        assert(port == 0x8000 && !value);
    else {
        assert(port == 0x8004 && (value & 0x04000000));
        mmio[0] = 0x1800;
        resets++;
    }
    selected = !selected;
}
#endif

static uint32_t reg_read(uint32_t r) { return mmio[r / 4]; }
static void reg_write(uint32_t r, uint32_t v)
{
    assert((command & 2) && r < sizeof(mmio) && !(r & 3));
    assert(r != 0x18);
#ifdef CIEL_E1000E
    if (r == 0 && (v & 0x04000000)) {
        assert((v & 4) && !(reg_read(8) & 0x80000));
        v = 0x1800;
        resets++;
    }
    if (r == 0x20) {
        assert((reg_read(0xf00) & 0x60) == 0x20);
        assert((v & 0xffe00000) == 0x08200000);
        v |= 0x10000000 | (bad_phy ? 0x40000000 : (v & 0x10000) ? 0x782d : 0x1000);
    }
    if (r == 0x14 && !stuck_rom) {
        unsigned address = v >> 2;
        assert(address < 3 && (v & 3) == 1);
        v |= 2 | ((uint32_t[]){0x1102, 0x3322, 0x5544}[address] << 16);
    }
#else
    assert(r || !(v & 0x04000000)); /* no MMIO reset */
    if (r == 0x20) {
        unsigned reg = v >> 16 & 31;
        assert((v & 0xffe00000) == 0x08200000 && reg <= 3);
        v |= 0x10000000 | (unsigned[]){0x1000, 0x7829, 0x0141, bad_phy ? 0x0c30 : 0x0c22}[reg];
    }
    if (r == 0x14 && !stuck_rom) {
        unsigned address = v >> 8;
        assert(address < 64 && (v & 255) == 1);
        unsigned word = address < 3 ? (unsigned[]){0x1102, 0x3322, 0x5544}[address] :
                        address == 63 ? checksum : 0;
        v |= 16 | (word << 16);
    }
#endif
    if (r == 0x2800 || r == 0x3800)
        assert((command & 4) && pages == 34);
    mmio[r / 4] = v;
}

bool driver_register(kernel_driver_t *d) { assert(d->match(&dev)); d->probe(&dev); return true; }
bool driver_unregister(kernel_driver_t *d)
{
    if (active)
        d->remove(&dev);
    return true;
}
void ethernet_attach(const ethernet_backend_t *b) { active = b; }
bool ethernet_available(void) { return active != NULL; }
void timer_sleep(uint32_t ms) {}
void klog(const char *fmt, ...) {}
void *kcalloc(size_t n, size_t size) { return calloc(n, size); }
void kfree(void *p) { free(p); }
volatile void *pci_mmio(const pci_device_t *p, unsigned bar, size_t bytes)
{
    assert(!bar && bytes == sizeof(mmio));
    command |= 2;
    return (volatile void *)(uintptr_t)0xc0220000; /* BAR0; accesses use reg_read/write */
}
bool pci_enable_bus_master(const pci_device_t *p) { command |= 4; return true; }
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t off, uint16_t value)
{
    assert(off == 4);
    command = value;
}
bool dma_alloc(dma_buffer_t *d, size_t n)
{
    assert(n <= 4096);
    if (pages == fail_at)
        return false;
    *d = (dma_buffer_t){.phys = 0x200000 + 4096 * pages++, .virt = malloc(n), .size = n};
    return d->virt != NULL;
}
void dma_zero(dma_buffer_t *d) { memset(d->virt, 0, d->size); }
void dma_free(dma_buffer_t *d)
{
    if (d->virt) {
        assert(!command && pages);
        free(d->virt);
        pages--;
    }
}

static void reject(void)
{
    assert(!ciel_module.init());
    ciel_module.cleanup();
    assert(!adapter && !active && !pages && !command && !(reg_read(0xf00) & 32));
}

int main(void)
{
#ifdef CIEL_E1000E
    pci.device_id = 0x108c;
    assert(!e1000_match(&dev));
    pci.device_id = 0x109a;
    pci.revision = 1;
    assert(!e1000_match(&dev));
    pci.revision = 0;
    mmio[8 / 4] = 0x80000;
    reject();
    assert(!resets);
    mmio[8 / 4] = 0;
    reject();
    mmio[0x10 / 4] = 0x200;
    mmio[0xf00 / 4] = 64;
    reject();
    assert(reg_read(0xf00) == 64);
    mmio[0xf00 / 4] = 8;
#else
    pci.device_id = 0x101e;
    pci.revision = 3;
    assert(!e1000_match(&dev));
    subsys = 0x05491014;
    pci.revision = 2;
    assert(!e1000_match(&dev));
    pci.revision = 3;
    reject();
    reset_port = 0x8000;
    mmio[0x5820 / 4] = 1;
    reject();
    mmio[0x5820 / 4] = 2;
    reject();
    assert(!resets);
    mmio[0x5820 / 4] = 0;
    reject(); /* no checksum */
    checksum = 0xbaba - 0x1102 - 0x3322 - 0x5544;
    mmio[0x5400 / 4] = 0x02020202;
    mmio[0x5404 / 4] = 0x80000202;
#endif
    bad_phy = true;
    reject();
    bad_phy = false;
    stuck_rom = true;
    reject();
    stuck_rom = false;
    for (fail_at = 0; fail_at < 34; fail_at++)
        reject();
    assert(ciel_module.init() && active && active->available());
    assert(!memcmp(active->mac(), "\x02\x11\x22\x33\x44\x55", 6));
#ifdef CIEL_E1000E
    assert(reg_read(0xf00) == 8 && reg_read(0x3828) == 0x1010000);
#else
    assert(reg_read(0x5400) == 0x33221102 && reg_read(0x5404) == 0x80005544);
#endif
    assert((reg_read(0) & 0x1844) == 0x40 && reg_read(0x2818) == 31);
    uint8_t frame[64] = {1};
    assert(!active->send(frame, 64));
    mmio[8 / 4] = 2;
    for (unsigned i = 0; i < 32; i++) {
        assert(active->send(frame, 64) && nic.tx_desc[i].command == 11);
        assert(reg_read(0x3818) == (i + 1) % 32);
        nic.rx_desc[i].length = 64;
        nic.rx_desc[i].status = i ? 3 : 1;
        memset((uint8_t *)nic.rx_buffers[i / 2].virt + (i & 1) * 2048, i, 64);
        assert(active->receive(frame, 64) == (i ? 64 : 0));
        assert(reg_read(0x2818) == i && (!i || frame[63] == i));
    }
    assert(!active->send(frame, 64));
    nic.tx_desc[0].status = 1;
    assert(active->send(frame, 64));
    nic.tx_desc[1].status = 1;
    mmio[8 / 4] = 0;
    assert(!active->send(frame, 64) && nic.tx_next == 1);
    mmio[8 / 4] = 2;
    assert(active->send(frame, 64) && nic.tx_next == 2);
    unsigned before = resets;
    ciel_module.cleanup();
    assert(resets == before + 1);
    assert(!adapter && !pages && !command && !active);
#ifdef CIEL_E1000E
    puts("82573L: PCIe drain, MDIO ownership, EEPROM, DMA failures, link and wrap: OK");
#else
    puts("82540EP: IBM subsystem, I/O reset, PHY ID, EEPROM checksum, DMA rollback and wrap: OK");
#endif
}
