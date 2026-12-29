#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <ciel/types.h>

#define ksnprintf snprintf
#include "../../kernel/drivers/bus/isa.c"

static kernel_device_t devices[5];
static unsigned total, bar, high;
static pci_device_t pci = {.irq_pin = 1, .irq_line = 11};

void klog(const char *fmt, ...) {}
uint32_t pci_config_read32(uint8_t b, uint8_t s, uint8_t f, uint8_t off)
{
    return off == 0x10 ? bar : off == 0x14 ? high : 0;
}
size_t device_count(void) { return total; }
kernel_device_t *device_at(size_t i) { assert(i < total); return &devices[i]; }
kernel_device_t *device_register(const char *name, device_bus_t bus, void *data)
{
    assert(total < ARRAY_SIZE(devices));
    kernel_device_t *d = &devices[total++];
    d->bus = bus;
    d->bus_data = data;
    snprintf(d->name, sizeof(d->name), "%s", name);
    return d;
}

int main(void)
{
    uint8_t nodes[] = {
        34, 0, 2, 0x0e, 0x8c, 0, 0x31, 4, 1, 0, 0, 0,
        0x47, 1, 0x20, 2, 0x20, 2, 1, 16, 0x23, 32, 0, 1,
        0x2a, 2, 0, 0x2a, 32, 2, 0x79, 0, 0x79, 0,
        32, 0, 5, 0x41, 0xd0, 5, 1, 7, 0, 0, 0, 0,
        0x4b, 0xf8, 3, 8, 0x22, 16, 0, 0x2a, 0, 0, 0x79, 0,
        0x22, 32, 0, 0x2a, 2, 0, 0x79, 0
    };
    for (unsigned i = 1; i < sizeof(nodes); i++) {
        if (i == 34)
            continue;
        isa_publish("root=live sb16=16", nodes, i);
        assert(!total);
    }
    isa_publish("root=live sb16=8", NULL, 0xffff);
    assert(!total);
    nodes[36] = 2;
    isa_publish("", nodes, sizeof(nodes));
    assert(!total);
    nodes[36] = 5;
    nodes[31] = 1;
    isa_publish("", nodes, sizeof(nodes));
    assert(!total);
    nodes[31] = 0;
    for (unsigned i = 12; i < 31; i++)
        nodes[31] -= nodes[i];
    device_register("pci", DEVICE_BUS_PCI, &pci);
    for (unsigned i = 0; i < 5; i++) {
        total = 1;
        nodes[47] = i == 0 ? 0x28 : 0xf8;
        nodes[48] = i == 0 ? 2 : 3;
        nodes[51] = i == 1 ? 32 : 16;
        nodes[54] = i == 2 ? 2 : 0;
        pci.irq_line = i == 3 ? 5 : 11;
        bar = i == 4 ? 0x225 : 0;
        isa_publish("root=live sb16=16", nodes, sizeof(nodes));
        assert(total == 3 && devices[2].bus == DEVICE_BUS_PNP);
    }
    total = 1;
    bar = 0x201;
    assert(pci_conflict(&pci, &sb)); /* possible 64-byte window starts below 220h */
    pci.header_type = 1;
    assert(pci_conflict(&pci, &sb));
    pci.header_type = 0;
    bar = 0x211;
    assert(!pci_conflict(&pci, &sb)); /* largest possible end is 21fh */
    bar = 0x80000004;
    high = 0x221;
    assert(!pci_conflict(&pci, &sb));
    assert(!reserve("invalid", &(isa_resources_t){0x220, 16, 32, 1, 5, false}));
    assert(!reserve("invalid", &(isa_resources_t){0x220, 16, 5, 1, 4, false}));
    isa_resources_t other = {0x300, 8, 7, 1, 6, false};
    device_register("other", DEVICE_BUS_ISA, &other);
    assert(!reserve("collision", &sb));
    total = 1;
    isa_publish("", nodes, sizeof(nodes));
    assert(total == 4 && !strcmp(devices[3].name, "isa:sb16") && sb.use16);
    assert(!reserve("duplicate", &sb));
    puts("PnP BIOS: current assignments, truncation, checksums and ISA/PCI conflicts: OK");
}
