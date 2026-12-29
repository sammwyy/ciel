/* Non-identity DMA and adverse PCI command readback on the QEMU NICs. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/device/driver.h>
#include <ciel/mm/dma.h>
#include <ciel/net/ethernet.h>

enum { PHYS = 0x200000, IO = 0xc000 };
static uint16_t pci_command;
static bool denied, stuck, invalid, allocated;
static const ethernet_backend_t *active;

#define CIEL_IO_H
#if defined(TEST_PCNET)
static unsigned reg, csr, style, init_address;
static uint8_t inb(uint16_t p) { return p == IO ? 2 : 0; }
static uint32_t inl(uint16_t p) { assert(p == IO + 0x18); return 0; }
static uint16_t inw(uint16_t p)
{
    if (p == IO + 0x14)
        return csr = 4;
    if (p == IO + 0x16)
        return reg == 20 && !invalid ? style : 0;
    assert(p == IO + 0x10 && !reg);
    return csr;
}
static void outw(uint16_t p, uint16_t value)
{
    if (p == IO + 0x12)
        reg = value;
    else if (p == IO + 0x16)
        style = value;
    else if (reg == 1)
        init_address = value;
    else if (reg == 2)
        init_address |= (unsigned)value << 16;
    else if (value == 1) {
        assert(init_address == PHYS && (pci_command & 4));
        csr = 0x100;
    } else
        csr = value == 4 ? 4 : 0x30;
}
#include "../../kernel/drivers/net/pcnet.c"
static kernel_driver_t *nic = &pcnet_driver;
static void verify(void)
{
    assert(rings->rx_base == PHYS + 32 && rings->tx_base == PHYS + 160);
    assert(rings->rx[0].address == PHYS + 224 && rings->tx[0].address == PHYS + 12512);
}
#elif defined(TEST_E100)
static unsigned pointer, clocks, word;
static bool high;
static void io_wait(void) {}
static uint8_t inb(uint16_t p) { return 0; }
static void outw(uint16_t p, uint16_t v)
{
    assert(p == IO + 14);
    if (!v) {
        if (clocks == 25)
            word++;
        clocks = 0;
    } else if (!high && (v & 1))
        clocks++;
    high = v & 1;
}
static uint16_t inw(uint16_t p)
{
    assert(p == IO + 14);
    return clocks < 9 || (clocks == 24 && !word && !invalid) ? 8 : 0;
}
static uint32_t inl(uint16_t p) { assert(p == IO + 16); return 0x10007824; }
static void outl(uint16_t p, uint32_t v)
{
    if (p == IO + 4)
        pointer = v;
    else if (p == IO + 8)
        word = 0;
}
static void outb(uint16_t p, uint8_t v);
#include "../../kernel/drivers/net/e100.c"
static kernel_driver_t *nic = &driver;
static void outb(uint16_t p, uint8_t v)
{
    if (p != IO + 2)
        return;
    assert(pci_command & 4);
    if (v == 0x10) {
        assert(pointer == PHYS + 8 * 1552);
        ((rings_t *)memory.virt)->tx[0].status = 0xa000;
    } else if (v == 1)
        assert(pointer == PHYS);
}
static void verify(void)
{
    assert(rings->rx[0].link == PHYS + 1552 && rings->rx[7].link == PHYS);
    assert(rings->tx[3].link == PHYS + 8 * 1552);
}
#else
#include "../../kernel/drivers/net/realtek.c"
static kernel_driver_t *nic = &realtek_driver;
static uint8_t regs[256] __attribute__((aligned(256))) = {2};
volatile void *pci_mmio(const pci_device_t *p, unsigned bar, size_t bytes)
{
    assert(bytes == 256 && bar == (p->device_id == 0x8168 ? 2 : 1));
    pci_command |= 2;
    return regs;
}
static void verify(void)
{
    if (tx_desc) {
        assert(R32(TX_BASE) == PHYS && R32(RX_BASE) == PHYS + 256);
        assert(tx_desc[0].low == PHYS + 4096 && rx_desc[0].low == PHYS + 12288);
    } else
        assert(R32(RX_BUFFER) == PHYS && R32(TX_BASE) == PHYS + 10240);
}
#endif

void timer_sleep(uint32_t ms)
{
#if !defined(TEST_E100) && !defined(TEST_PCNET)
    if (!invalid)
        regs[0x37] = 0;
#endif
}
uint64_t timer_ticks(void) { return 1000; }
void klog(const char *fmt, ...) {}
bool driver_register(kernel_driver_t *d) { abort(); }
bool wifi_present(void) { return false; }
bool ethernet_available(void) { return active != NULL; }
void ethernet_attach(const ethernet_backend_t *b) { active = b; }
uint16_t pci_io_bar(const pci_device_t *p, unsigned bar, size_t n)
{
    pci_command |= 1;
    return IO;
}
bool pci_enable_bus_master(const pci_device_t *p)
{
    assert(allocated);
    if (!denied)
        pci_command |= 4;
    return !denied;
}
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t off, uint16_t v)
{
    assert(off == 4);
    if (!stuck)
        pci_command = v;
}
uint16_t pci_config_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    assert(off == 4);
    return pci_command;
}
bool dma_alloc(dma_buffer_t *m, size_t n)
{
    assert(!allocated);
    *m = (dma_buffer_t){.phys = PHYS, .virt = malloc(n), .size = n};
    allocated = true;
    return true;
}
void dma_zero(dma_buffer_t *m) { memset(m->virt, 0, m->size); }
void dma_free(dma_buffer_t *m)
{
    assert(allocated && !(pci_command & 4) && !active);
    free(m->virt);
    allocated = false;
    *m = (dma_buffer_t){0};
}

int main(void)
{
    pci_device_t pci = {.class_code = 2, .command = 0x100};
    kernel_device_t dev = {.bus_data = &pci};
    pci_command = pci.command;
    invalid = true;
    assert(!nic->probe(&dev) && !allocated && !active && pci_command == pci.command);
    invalid = false;
    denied = true;
    assert(!nic->probe(&dev) && !allocated && !active && pci_command == pci.command);
    denied = false;
    for (unsigned i = 0; i < 3; i++) {
        pci.device_id = i == 1 ? 0x8168 : 0x8139;
        assert(nic->probe(&dev) && active && active->available());
        verify();
        stuck = i == 2;
        nic->remove(&dev);
        assert(!active && allocated == stuck);
        if (stuck)
            assert(!nic->probe(&dev) && !active && (pci_command & 4));
        else
            assert(pci_command == pci.command);
    }
    printf("%s: PCI rollback, DMA addresses, detach, rebind and quarantine: OK\n", nic->name);
}
