/* Simulated task file, with a single volatile sector per target. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static uint32_t bars[6], mmio[1024], links[2], cfg20;
static uint8_t bm[16];
static unsigned enabled, native, io_base, control_port, slave, selected;
static unsigned writes, word, flushes, allocated;
static bool failed, timeout, reject;
static unsigned busy_reads;
static uint16_t sectors[2][256];
static uint8_t task[8];
static void io_wait(void) {}
unsigned timer_phase_us(void)
{
    static unsigned sample;
    return (++sample * 10) % 1000;
}
static uint32_t inl(uint16_t port)
{
    assert(port == 0xd000 || port == 0xd040);
    return links[port == 0xd040];
}
static uint8_t inb(uint16_t port)
{
    if (port == 0xc800 || port == 0xc802 || port == 0xc808 || port == 0xc80a)
        return bm[port - 0xc800];
    assert(port >= io_base && port <= io_base + 7);
    if (port == io_base + 7 && busy_reads) {
        busy_reads--;
        return 128;
    }
    return port == io_base + 7 ? (failed ? 1 : timeout ? 128 : 0x48) : task[port - io_base];
}
static void outb(uint16_t port, uint8_t byte)
{
    writes++;
    if (port == control_port) {
        assert(byte == 2);
        return;
    }
    assert(port >= io_base && port <= io_base + 7);
    task[port - io_base] = byte;
    if (port == io_base + 6) {
        slave = (byte >> 4) & 1;
        selected |= 1u << slave;
    }
    if (port == io_base + 7) {
        word = 0;
        if (byte == 0xe7)
            flushes++;
        else if (byte != 0xec)
            assert((byte == 0x20 || byte == 0x30) && task[2] == 1 && task[3] == 7);
    }
}
static void insw(uint16_t port, void *dest, size_t words)
{
    assert(port == io_base && words == 256);
    if (task[7] == 0xec) {
        uint16_t *id = dest;
        memset(id, 0, 512);
        id[49] = 512;
        id[60] = 8;
    } else {
        assert(task[7] == 0x20);
        memcpy(dest, sectors[slave], 512);
    }
}
static void outw(uint16_t port, uint16_t value)
{
    assert(port == io_base && task[7] == 0x30 && word < 256);
    sectors[slave][word++] = value;
}

#include "../../kernel/drivers/block/ata.c"

static block_device_t *disks[2];
bool driver_register(kernel_driver_t *d) { abort(); }
uint32_t arch_cycle_sample(void) { return 0; }
void klog(const char *fmt, ...) {}
void *kcalloc(size_t n, size_t width) { allocated++; return calloc(n, width); }
void kfree(void *p) { allocated--; free(p); }
int ksnprintf(char *buf, size_t n, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int result = vsnprintf(buf, n, fmt, ap);
    va_end(ap);
    return result;
}
bool block_device_register(block_device_t *dev)
{
    if (reject)
        return false;
    disks[slave] = dev;
    return true;
}
void block_monitor(block_monitor_t *m, void (*fn)(void *), void *arg) { abort(); }
void block_remove(block_device_t *dev) { abort(); }
uint32_t pci_config_read32(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    if (off == 0x50)
        return cfg20;
    assert(off >= 0x10 && off <= 0x24 && !(off & 3));
    return bars[(off - 0x10) / 4];
}
uint8_t pci_config_read8(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    assert(off == 0x40 || off == 0x42);
    return off == 0x40 ? enabled : native;
}
volatile void *pci_mmio(const pci_device_t *p, unsigned bar, size_t n)
{
    assert(bar == 5 && n == (p->vendor_id == 0x10de ? 4096 : p->device_id == 0x3114 ? 1024 : 512));
    return mmio;
}

static void exercise(unsigned target)
{
    block_device_t *d = disks[target];
    uint16_t src[256], dst[256];
    memset(src, 0xa5 + target, sizeof(src));
    assert(d && d->sector_count == 8 && !d->write(d, 8, src, 1));
    assert(d->write(d, 7, src, 1));
    busy_reads = 1100000;
    assert(d->flush(d) && !busy_reads && slave == target);
    failed = true;
    assert(!d->read(d, 7, dst, 1));
    failed = false;
    timeout = true;
    assert(!d->read(d, 7, dst, 1));
    timeout = false;
    assert(d->read(d, 7, dst, 1) && !memcmp(src, dst, 512));
}

static void release(unsigned slot)
{
    kfree(channels[slot]);
    channels[slot] = NULL;
    assert(!allocated);
    disks[0] = disks[1] = NULL;
    writes = selected = 0;
}

static void nforce(bool ck804)
{
    pci_device_t p = {.vendor_id = 0x10de, .device_id = ck804 ? 0x0054 : 0x00e3,
                      .class_code = 1, .subclass = 4, .prog_if = 0x85, .command = 1};
    kernel_device_t d = {.bus_data = &p};
    p.revision = ck804 ? 0xa3 : 0xa2;
    assert(!nv_match(&d) && !match(&d));
    p.subclass = 1;
    p.revision++;
    assert(!nv_match(&d) && !match(&d));
    p.revision--;
    assert(nv_match(&d) && !match(&d));
    bars[0] = 0x9e1;
    bars[1] = 0xbe1;
    bars[2] = 0x961;
    bars[3] = 0x9e5; /* control window aliases primary task file */
    bars[4] = 0xc801;
    bars[5] = ck804 ? 0xfe02c000 : 0xd001;
    assert(!nv_probe(&d) && !writes);
    bars[3] = 0xb61;
    if (ck804) {
        assert(!nv_probe(&d));
        p.command = 3;
        assert(!nv_probe(&d)); /* BAR5 disabled */
        cfg20 = 0x10004;
        assert(!nv_probe(&d) && !writes);
        cfg20 = 4;
    }
    mmio[0] = links[0] = 0x213; /* partial power */
    mmio[16] = links[1] = 0x123;
    if (!ck804)
        assert(!nv_probe(&d) && !writes);
    links[1] = 0x113;
    bm[8] = 1;
    assert(!nv_probe(&d) && !writes);
    bm[8] = 0;
    bm[10] = 1;
    assert(!nv_probe(&d) && !writes);
    bm[10] = 0;
    io_base = 0x960;
    control_port = 0xb62;
    reject = true;
    assert(!nv_probe(&d) && !allocated && !channels[1]);
    reject = false;
    assert(nv_probe(&d) && selected == 1);
    exercise(0);
    release(1);
    p.device_id = ck804 ? 0x0055 : 0x00ee;
    mmio[0] = links[0] = 0x113;
    mmio[16] = links[1] = 0;
    io_base = 0x9e0;
    control_port = 0xbe2;
    assert(nv_match(&d) && nv_probe(&d) && selected == 1);
    exercise(0);
    release(0);
}

int main(void)
{
    pci_device_t p = {.vendor_id = 0x1106, .device_id = 0x3249, .class_code = 1,
                      .revision = 0x80, .subclass = 4, .prog_if = 0x8f, .command = 1};
    kernel_device_t d = {.bus_data = &p};
    assert(!vt6421_match(&d));
    p.subclass = 1;
    assert(vt6421_match(&d) && !ide_driver.match(&d));
    bars[0] = 0xc001;
    bars[1] = 0xc011;
    bars[5] = 0xd001;
    enabled = 1;
    native = 0xc0;
    links[0] = 0x113;
    assert(!vt6421_probe(&d) && !writes);
    links[1] = 0x113;
    io_base = 0xc010;
    control_port = 0xc01a;
    reject = true;
    assert(!vt6421_probe(&d) && !allocated && !channels[1]);
    reject = false;
    assert(vt6421_probe(&d) && selected == 1);
    exercise(0);
    release(1);
    p = (pci_device_t){.vendor_id = 0x1095, .device_id = 0x3114, .class_code = 1,
                       .revision = 2, .subclass = 4, .command = 3};
    assert(!sil_match(&d));
    p.subclass = 0x80;
    assert(sil_match(&d));
    io_base = 0xc000;
    control_port = 0xc012;
    mmio[0x104 / 4] = mmio[0x304 / 4] = 0x113;
    mmio[0x200 / 4] = 2;
    assert(!sil_probe(&d) && !writes);
    mmio[0x200 / 4] = 0;
    assert(sil_probe(&d) && selected == 3);
    exercise(1);
    exercise(0);
    release(0);
    p.device_id = 0x3112;
    assert(sil_match(&d) && sil_probe(&d) && selected == 1);
    exercise(0);
    release(0);
    nforce(false);
    nforce(true);
    assert(flushes == 8);
    puts("VT6421A, SiI3112A/3114, nForce3 and CK804: PIO, selection, rollback, errors and flush: OK");
}
