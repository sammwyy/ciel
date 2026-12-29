/* Windowed 3C90x register model, never execute port I/O on the host. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static uint8_t inb(uint16_t port);
static uint16_t inw(uint16_t port);
static uint32_t inl(uint16_t port);
static void outb(uint16_t port, uint8_t value);
static void outw(uint16_t port, uint16_t value);
static void outl(uint16_t port, uint32_t value);
static void io_wait(void) {}
#include "../../../kernel/drivers/net/3c59x.c"

static unsigned window, eeprom, download, upload, tx_error, resets, resumes;
static unsigned station_words[3], stuck, bus_master;
static unsigned clocks, header, bit;
static unsigned options, transceiver, free_thresh, phy_address, ticks;
static unsigned product, compatibility, capabilities, dn_poll;
static bool beat;
static const ethernet_backend_t *active;

static uint8_t inb(uint16_t port)
{
    assert(port == 0x101b);
    return tx_error;
}

static uint16_t inw(uint16_t port)
{
    if (port == 0x100e)
        return stuck == 1 ? 0x1000 : 0;
    if (!window && port == 0x100c) {
        if (eeprom == 3)
            return product;
        if (eeprom == 14)
            return compatibility;
        if (eeprom == 16)
            return capabilities;
        assert(eeprom >= 10 && eeprom <= 12);
        return (uint16_t[]){0x0050, 0xda12, 0x3456}[eeprom - 10];
    }
    if (window == 3 && port == 0x1008)
        return options;
    if (window == 4 && port == 0x100a)
        return beat ? 0x8c0 : 0xc0;
    if (window == 4 && port == 0x1008)
        return bit << 1;
    return 0;
}

static uint32_t inl(uint16_t port) { return port == 0x1024 ? download : 0; }
static void outb(uint16_t port, uint8_t value)
{
    if (port == 0x102f)
        free_thresh = value;
    else if (port == 0x102d)
        dn_poll = value;
    else
        tx_error = value;
}

static void outw(uint16_t port, uint16_t value)
{
    if (port == 0x100e) {
        if ((value & 0xfff8) == 0x800)
            window = value & 7;
        if (value == 0x5800)
            resets++;
        if (value == 0x3001)
            resumes++;
        if (value == 0x2000 && stuck == 2)
            stuck = 1;
    } else if (!window && port == 0x100a) {
        assert((value & 0xffc0) == 0x80);
        eeprom = value & 63;
    } else if (window == 2 && port < 0x1006) {
        station_words[(port - 0x1000) / 2] = value;
    } else if (window == 4 && port == 0x1008 && (value & 1)) {
        if (value & 4) {
            header = ((header << 1) | ((value >> 1) & 1)) & 0x3fff;
            clocks = 0;
        } else {
            assert((header >> 10) == 6);
            unsigned data = (header & 31) == 1 ? 0x24 : 0x100;
            bit = clocks >= 2 && clocks < 18 ? (data >> (17 - clocks)) & 1 : 0;
            if (((header >> 5) & 31) != phy_address)
                bit = 1;
            clocks++;
        }
    }
}

static void outl(uint16_t port, uint32_t value)
{
    if (port == 0x1000)
        transceiver = value >> 20;
    if (port == 0x1024)
        download = value;
    if (port == 0x1038)
        upload = value;
}

bool ethernet_available(void) { return active != NULL; }
void ethernet_attach(const ethernet_backend_t *backend) { active = backend; }
bool wifi_present(void) { return false; }
uint64_t timer_ticks(void) { return ticks; }
uint16_t pci_io_bar(const pci_device_t *p, unsigned bar, size_t length)
{
    assert(!bar && length == (p->device_id == 0x9055 || p->device_id == 0x9200 ? 128 : 64));
    return 0x1000;
}
bool pci_enable_bus_master(const pci_device_t *p) { bus_master = 4; return true; }
void pci_config_write16(uint8_t b, uint8_t s, uint8_t f, uint8_t o, uint16_t v) { bus_master = v; }
uint16_t pci_config_read16(uint8_t b, uint8_t s, uint8_t f, uint8_t o) { return bus_master; }
bool dma_alloc(dma_buffer_t *m, size_t n)
{
    *m = (dma_buffer_t){.virt = malloc(n), .phys = 0x200000, .size = n};
    return m->virt != NULL;
}
void dma_zero(dma_buffer_t *m) { memset(m->virt, 0, m->size); }
void dma_free(dma_buffer_t *m)
{
    assert(!bus_master);
    free(m->virt);
    *m = (dma_buffer_t){0};
}
bool driver_register(kernel_driver_t *d) { abort(); }
void klog(const char *format, ...) { abort(); }

int main(void)
{
    pci_device_t p = {.vendor_id = 0x10b7, .device_id = 0x9055, .class_code = 2};
    kernel_device_t dev = {.bus_data = &p};
    options = 2;
    phy_address = 24;
    p.revision = 0x40;
    assert(!driver.match(&dev));
    p.revision = 0x24;
    assert(driver.match(&dev));
    stuck = 1;
    assert(!probe(&dev) && !active && !memory.virt);
    stuck = 2;
    assert(!probe(&dev) && !active && !memory.virt && !bus_master);
    stuck = 0;
    assert(probe(&dev) && active && upload == 0x200000);
    assert(station_words[0] == 0x5000 && station_words[2] == 0x5634);
    assert(lists->up[7].next == upload && lists->up[0].length == 0x80000600);
    assert(linked);
    unsigned before = resets;
    tx_error = 0x90;
    uint8_t frame[64] = {1, 2, 3};
    assert(active->send(frame, 42) && resets > before && download == upload + 128);
    assert(lists->down.length == 0x8000003c && !memcmp(lists->output, frame, 60));
    assert(!active->send(frame, 42));
    before = resumes;
    lists->up[0].status = 0xc040;
    lists->up[1].status = 0x87ff;
    lists->up[2].status = 0x8040;
    memset(lists->input[2], 0x5a, 64);
    assert(active->receive(frame, 64) == 64 && frame[63] == 0x5a);
    assert(resumes == before + 3 && !lists->up[0].status && !lists->up[2].status);
    assert(transceiver == 8 && !free_thresh);
    driver.remove(&dev);
    assert(!active && !lists && !memory.virt && !bus_master && !download && !upload);
    p.device_id = 0x9200;
    assert(!driver.match(&dev));
    p.revision = 0x78;
    assert(driver.match(&dev) && !probe(&dev) && !bus_master);
    product = 0x9200;
    capabilities = 0x72a2;
    compatibility = 0x100;
    assert(!probe(&dev) && !memory.virt);
    compatibility = 0;
    capabilities &= ~0x200;
    assert(!probe(&dev) && !memory.virt);
    capabilities |= 0x200;
    dn_poll = 5;
    assert(probe(&dev) && !dn_poll && linked && phy == 24);
    assert(active->send(frame, 61) && !lists->down.status && lists->down.length == 0x8000003d);
    lists->up[0].status = 0x8040;
    assert(active->receive(frame, 64) == 64);
    phy_address = 0;
    ticks += 1000;
    download = 0;
    assert(!active->send(frame, 61));
    phy_address = 24;
    ticks += 1000;
    assert(active->send(frame, 61));
    for (unsigned i = 0; i < 2; i++) {
        driver.remove(&dev);
        assert(!active && !memory.virt && !bus_master && !download && !upload);
        free_thresh = 0;
        p.device_id = i ? 0x9000 : 0x9050;
        p.revision = 0;
        assert(driver.match(&dev) && !probe(&dev));
        options = i ? 8 : 64;
        phy_address = 7;
        assert(probe(&dev) && free_thresh == 6 && transceiver == (i ? 0 : 6));
        if (i) {
            assert(!active->send(frame, 61));
            beat = true;
            ticks += 1000;
        } else
            assert(phy == 7);
        assert(active->send(frame, 61) && lists->down.status == 62);
        assert(lists->down.length == 0x8000003e && !lists->output[61]);
    }
    driver.remove(&dev);
    assert(!active && !memory.virt && !bus_master);
    puts("3C900/905/905B/905C EEPROM, media, descriptor ownership, errors and rollback: OK");
}
