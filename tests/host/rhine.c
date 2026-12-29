/* Model the PHY and ring DMA at a non-identity physical address. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static uint8_t regs[256] = {2, 0, 0, 0, 0, 1};
static uint16_t phy[32] = {[1] = 0x7824, [4] = 0x1e1, [5] = 0x141};
static uint32_t receive_base, transmit_base;
static unsigned ticks, restored;
static bool resetting, stalled, master;

static void io_wait(void) {}
static void outb(uint16_t port, uint8_t value)
{
    assert(port >= 0x1000 && port < 0x1100);
    regs[port - 0x1000] = value;
    if (port == 0x1009 && !resetting)
        regs[9] &= 0x7f;
    if (port == 0x1070 && !stalled)
        regs[0x70] = 0;
}
static void outw(uint16_t port, uint16_t value) { assert(port == 0x100c || port == 0x100e); }
static void outl(uint16_t port, uint32_t value)
{
    assert(master);
    if (port == 0x1018)
        receive_base = value;
    else {
        assert(port == 0x101c);
        transmit_base = value;
    }
}
static uint8_t inb(uint16_t port)
{
    assert(port >= 0x1000 && port < 0x1100);
    return regs[port - 0x1000] | (port == 0x1071 ? 0x80 : 0);
}
static uint16_t inw(uint16_t port)
{
    assert(port == 0x1072 && regs[0x71] < 32);
    return phy[regs[0x71]];
}

#include "../../kernel/drivers/net/rhine.c"

static const ethernet_backend_t *active;
bool ethernet_available(void) { return active != NULL; }
void ethernet_attach(const ethernet_backend_t *b) { active = b; }
bool wifi_present(void) { return false; }
uint64_t timer_ticks(void) { return ticks; }
void klog(const char *fmt, ...) {}
bool driver_register(kernel_driver_t *d) { abort(); }
uint16_t pci_io_bar(const pci_device_t *p, unsigned bar, size_t n)
{
    assert(!bar && n == 256);
    return 0x1000;
}
bool pci_enable_bus_master(const pci_device_t *p) { return master; }
uint16_t pci_config_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    assert(off == 4);
    return master ? 5 : 1;
}
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t off, uint16_t v)
{
    assert(off == 4 && v == 1);
    master = false;
    restored++;
}
bool dma_alloc(dma_buffer_t *m, size_t n)
{
    *m = (dma_buffer_t){.virt = malloc(n), .phys = 0x300000, .size = n};
    return m->virt != NULL;
}
void dma_zero(dma_buffer_t *m) { memset(m->virt, 0, m->size); }
void dma_free(dma_buffer_t *m) { free(m->virt); *m = (dma_buffer_t){0}; }

int main(void)
{
    pci_device_t pci = {.vendor_id = 0x1106, .device_id = 0x3065, .class_code = 2, .command = 1};
    kernel_device_t dev = {.bus_data = &pci};
    assert(!driver.match(&dev));
    pci.revision = 0x40;
    assert(driver.match(&dev));
    pci.device_id = 0x3106;
    pci.revision = 0x95;
    assert(driver.match(&dev));
    resetting = true;
    assert(!probe(&dev));
    resetting = false;
    stalled = true;
    assert(!probe(&dev));
    stalled = false;
    assert(!probe(&dev) && restored == 3 && !memory.virt && !active);
    master = true;
    assert(probe(&dev) && active && active->available());
    assert(receive_base == 0x300000 && transmit_base == 0x300080 && regs[9] == 4);
    assert(rings->in[7].next == receive_base && rings->out[3].next == transmit_base);
    uint8_t frame[128] = {2, 1, 3};
    for (unsigned i = 0; i < 4; i++)
        assert(active->send(frame, 42));
    assert(!active->send(frame, 42) && rings->out[0].control == 0x60003c);
    assert(!memcmp((uint8_t *)memory.virt + (rings->out[0].address - receive_base), frame, 60));
    rings->out[0].status = 0;
    phy[1] &= ~4;
    ticks += 1000;
    assert(!active->send(frame, 64));
    phy[1] |= 4;
    phy[5] = 0x20;
    ticks += 1000;
    assert(active->send(frame, 64) && !regs[9] && mode == 0x20);
    rings->in[0].status = 0x00408302; /* CRC */
    rings->in[1].status = 0x00408200; /* first fragment only */
    rings->in[2].status = 0x08008300; /* too long */
    rings->in[3].status = 0x00408300;
    memset(rings->input[3], 0x7b, 64);
    assert(active->receive(frame, sizeof(frame)) == 60 && frame[59] == 0x7b && !frame[60]);
    for (unsigned i = 0; i < 4; i++)
        assert(rings->in[i].status == 0x80000000);
    driver.remove(&dev);
    assert(!active && !rings && !master && !memory.virt && regs[8] == 4);
    master = true;
    assert(probe(&dev) && !rx && !tx && mode == 0x20);
    driver.remove(&dev);
    puts("Rhine PHY negotiation, DMA ownership, malformed frames and rollback: OK");
}
