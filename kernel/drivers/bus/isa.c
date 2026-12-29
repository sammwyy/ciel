/* Only publish an explicit assignment. No isolation sequence or writes
 * to possible ISA addresses during discovery. */
#include <ciel/device/driver.h>
#include <ciel/device/isa.h>
#include <ciel/lib/string.h>

static bool reserve(const char *name, isa_resources_t *r)
{
    static unsigned irqs = 0x7107, dma = 1 << 4; /* platform IRQs and cascade */
    unsigned channels = (1u << r->dma8) | (1u << r->dma16);
    if ((irqs & (1u << r->irq)) || (dma & channels))
        return false;
    for (size_t i = 0; i < device_count(); i++) {
        const kernel_device_t *d = device_at(i);
        if (!d->bus_data)
            continue;
        if (d->bus == DEVICE_BUS_ISA) {
            const isa_resources_t *other = d->bus_data;
            if (other->port < r->port + r->count && r->port < other->port + other->count)
                return false;
        } else if (d->bus == DEVICE_BUS_PCI) {
            const pci_device_t *p = d->bus_data;
            if (p->irq_pin && p->irq_line == r->irq)
                return false;
            if (p->header_type & 0x7f)
                continue;
            for (unsigned bar = 0; bar < 6; bar++) {
                uint32_t raw = pci_config_read32(p->bus, p->slot, p->func, 0x10 + bar * 4);
                if ((raw & 1) && (raw & ~3u) >= r->port && (raw & ~3u) < r->port + r->count)
                    return false;
            }
        }
    }
    if (!device_register(name, DEVICE_BUS_ISA, r))
        return false;
    irqs |= 1u << r->irq;
    dma |= channels;
    return true;
}

void isa_publish(const char *cmdline)
{
    static isa_resources_t sb = {0x220, 16, 5, 1, 5, false};
    const char *arg = strstr(cmdline, " sb16=");
    if (!arg)
        return;
    arg += 6;
    sb.use16 = !strncmp(arg, "16", 2);
    if (!sb.use16 && *arg != '8')
        return;
    arg += sb.use16 ? 2 : 1;
    if (*arg && *arg != ' ')
        return;
    if (!reserve("isa:sb16", &sb)) {
        klog("[isa ] SB16 assignment unavailable\n");
        return;
    }
    klog("[isa ] SB16 %04x IRQ %u DMA %u/%u\n", sb.port, sb.irq, sb.dma8, sb.dma16);
}
