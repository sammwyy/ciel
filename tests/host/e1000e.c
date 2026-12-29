/* PCIe 82573L: assert ownership transitions and observe ring publication. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CIEL_E1000E
#define CIEL_MODULE
#include "../../kernel/drivers/net/e1000.c"

static unsigned mmio[32768], pages, fail_at = 34, command, resets;
static bool bad_phy, stuck_rom;
static const ethernet_backend_t *active;
static pci_device_t pci = {.vendor_id = 0x8086, .device_id = 0x109a, .class_code = 2};
static kernel_device_t dev = {.bus = DEVICE_BUS_PCI, .bus_data = &pci};

static uint32_t reg_read(uint32_t r) { return mmio[r / 4]; }
static void reg_write(uint32_t r, uint32_t v)
{
    assert((command & 2) && r < sizeof(mmio) && !(r & 3));
    assert(r != 0x18);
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
    return mmio;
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
    assert(reg_read(0xf00) == 8 && reg_read(0x3828) == 0x1010000);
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
    ciel_module.cleanup();
    assert(!adapter && !pages && !command && !active);
    puts("82573L: PCIe drain, MDIO ownership, EEPROM, DMA failures, link and wrap: OK");
}
