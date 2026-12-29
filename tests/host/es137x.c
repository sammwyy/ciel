#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <ciel/types.h>

#define CIEL_IO_H
static uint32_t inl(uint16_t port);
static void outl(uint16_t port, uint32_t value);
static void outw(uint16_t port, uint16_t value);
#include "../../kernel/drivers/audio/es137x.c"

static uint32_t regs[16], pcm[8192];
static uint16_t converter[128], mixer_regs[128];
static unsigned ak, writes;
static bool busy, vmware;
static cyclic_output_t output;

static uint32_t inl(uint16_t port)
{
    assert(port >= 0x800 && port < 0x840);
    if (busy && port == 0x810)
        return 1 << 23;
    return regs[(port - 0x800) / 4];
}

static void outl(uint16_t port, uint32_t value)
{
    assert(port >= 0x800 && port < 0x840);
    if (port == 0x810 && value & (1 << 24)) {
        assert(value & (1 << 22));
        converter[value >> 25] = value;
        writes++;
    }
    if (port == 0x814) {
        assert(inl(0x810) == 0x10000 && value >> 16 < 128);
        mixer_regs[value >> 16] = value;
    }
    regs[(port - 0x800) / 4] = value;
}

static void outw(uint16_t port, uint16_t value)
{
    assert(port == 0x810);
    ak++;
}

void timer_sleep(uint32_t ms) {}
void klog(const char *fmt, ...) {}
bool driver_register(kernel_driver_t *d) { return false; }
size_t device_count(void) { return vmware; }
kernel_device_t *device_at(size_t i)
{
    static pci_device_t p = {.vendor_id = 0x15ad};
    static kernel_device_t d = {.bus = DEVICE_BUS_PCI, .bus_data = &p};
    return &d;
}
bool audio_attach_cyclic(kernel_device_t *d, cyclic_init_t fn) { return fn(d, &output); }
uint16_t pci_io_bar(const pci_device_t *p, unsigned bar, size_t n)
{
    assert(!bar && n == 64 && !vmware);
    return 0x800;
}
bool pci_enable_bus_master(const pci_device_t *p) { return true; }
bool dma_alloc(dma_buffer_t *d, size_t n)
{
    assert(n == sizeof(pcm));
    *d = (dma_buffer_t){.phys = 0x120000, .virt = pcm, .size = n};
    return true;
}

int main(void)
{
    pci_device_t p = {.class_code = 4, .subclass = 1, .vendor_id = 0x1274, .device_id = 0x1371};
    kernel_device_t d = {.bus = DEVICE_BUS_PCI, .bus_data = &p};
    vmware = true;
    assert(!driver.match(&d));
    vmware = false;
    busy = true;
    assert(driver.match(&d) && !probe(&d) && !memory.virt && !writes);
    busy = false;
    assert(probe(&d) && output.rate == 48000 && !ak && writes == 128);
    assert(converter[0x75] == 0x4000 && converter[0x7e] == 0x1000 && mixer_regs[0x18] == 0x808);
    for (unsigned i = 0; i < 2; i++) {
        if (i) {
            p.device_id = 0x5000;
            assert(driver.match(&d) && probe(&d) && ak && writes == 128 && output.rate == 44100);
        }
        assert(output.prepare() && inl(0x80c) == 12 && inl(0x838) == 0x120000);
        assert(inl(0x83c) == 8191 && inl(0x828) == 1023);
        output.run(true);
        assert(inl(0x800) & 32);
        for (unsigned j = 0; j <= 8; j++) {
            outl(0x83c, (j << 26) | 8191);
            assert(output.position() == j % 8);
        }
        output.run(false);
        assert(!(inl(0x800) & 32));
    }
    puts("AudioPCI: ES1371 SRC and AC97, ES1370 AK4531, DAC2 wrap, busy and VMware exclusion: OK");
}
