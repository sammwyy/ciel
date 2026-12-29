/* Read-only PnP BIOS assignments, never an ISA isolation sequence. */
#include <ciel/boot_info.h>
#include <ciel/device/driver.h>
#include <ciel/device/isa.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

static isa_resources_t sb = {0x220, 16, 5, 1, 5, false};

static unsigned word(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

/* PnP ISA 1.0a section 6.2. Only the first block is allocated. Never
 * infer an assignment from alternatives or compatible device IDs. */
static bool assigned(const isa_pnp_node_t *node, bool *found, bool *conflict)
{
    const uint8_t *p = node->resources, *end = (const uint8_t *)node + node->size;
    unsigned irqs = 0, dma = 0, overlaps = 0;
    bool exact = false;
    while (p < end) {
        unsigned tag = *p++, n = tag & 7;
        if (tag & 128) {
            if (end - p < 2)
                return false;
            n = word(p);
            p += 2;
        }
        if (n > (unsigned)(end - p))
            return false;
        if (tag == 0x79) {
            if (*p) {
                uint8_t sum = 0;
                for (const uint8_t *q = node->resources; q <= p; q++)
                    sum += *q;
                if (sum)
                    return false;
            }
            unsigned channels = (1u << sb.dma8) | (1u << sb.dma16);
            bool creative = !memcmp(node->id, "\x0e\x8c\x00\x01", 4) ||
                            !memcmp(node->id, "\x0e\x8c\x00\x31", 4);
            if (creative && exact && overlaps == 1 && irqs == (1u << sb.irq) &&
                dma == channels && !*found)
                *found = true;
            else if (overlaps || (irqs & (1u << sb.irq)) || (dma & channels))
                *conflict = true;
            return true;
        }
        if (tag == 0x22 || tag == 0x23 || tag == 0x2a) {
            unsigned mask = tag == 0x2a ? p[0] : word(p);
            if (mask & (mask - 1))
                return false;
            if (tag == 0x2a)
                dma |= mask;
            else {
                if (tag == 0x23 && p[2] != 1 && mask == (1u << sb.irq))
                    *conflict = true;
                irqs |= mask;
            }
        } else if (tag == 0x47 || tag == 0x4b) {
            unsigned base = word(p + (tag == 0x47)), count = p[n - 1];
            unsigned limit = tag == 0x47 && (p[0] & 1) ? 65536 : 1024;
            if (base + count > limit || (tag == 0x47 && (p[0] > 1 || word(p + 3) != base)))
                return false;
            if (count && base < sb.port + sb.count && sb.port < base + count) {
                overlaps++;
                exact = base == sb.port && count == sb.count;
            }
        } else if (!(tag & 128) && (tag >> 3) != 14)
            return false;
        p += n;
    }
    return false;
}

static bool publish_nodes(const uint8_t *nodes, size_t bytes, bool *found)
{
    if (bytes > BOOT_PNP_LIMIT)
        return false;
    bool conflict = false;
    uint8_t seen[32] = {0};
    size_t pos = 0;
    while (pos < bytes) {
        const isa_pnp_node_t *node = (const void *)(nodes + pos);
        if (bytes - pos < sizeof(*node) || node->size > bytes - pos ||
            node->size < sizeof(*node) || node->handle == 255 ||
            (seen[node->handle / 8] & (1 << (node->handle % 8))) ||
            !assigned(node, found, &conflict))
            return false;
        seen[node->handle / 8] |= 1 << (node->handle % 8);
        pos += node->size;
    }
    /* No partial lists on malformed input. PMM reserves the first MiB. */
    for (pos = 0; pos < bytes;) {
        const isa_pnp_node_t *node = (const void *)(nodes + pos);
        char name[DEVICE_NAME_SIZE];
        ksnprintf(name, sizeof(name), "pnp:%02x:%02x%02x%02x%02x", node->handle,
                  node->id[0], node->id[1], node->id[2], node->id[3]);
        if (!device_register(name, DEVICE_BUS_PNP, (void *)node))
            return false;
        pos += node->size;
    }
    return !conflict;
}

static bool pci_conflict(const pci_device_t *p, const isa_resources_t *r)
{
    if (p->irq_pin && p->irq_line == r->irq)
        return true;
    unsigned type = p->header_type & 0x7f;
    unsigned bars = type == 0 ? 6 : type == 1 ? 2 : 0;
    for (unsigned bar = 0; bar < bars; bar++) {
        uint32_t raw = pci_config_read32(p->bus, p->slot, p->func, 0x10 + bar * 4);
        if (!(raw & 1)) {
            if ((raw & 6) == 4)
                bar++; /* high half of a 64-bit memory address */
            continue;
        }
        unsigned base = raw & ~3u;
        if (!base || base >= r->port + r->count)
            continue;
        /* PCI BARs are naturally aligned powers of two. The low set bit
         * bounds the window without rewriting an active device's BAR. */
        if (base + (base & -base) > r->port)
            return true;
    }
    return false;
}

static bool reserve(const char *name, isa_resources_t *r)
{
    static unsigned irqs = 0x7107, dma = 1 << 4; /* platform IRQs and cascade */
    if (!r->count || !r->port || r->port + r->count > 65536 ||
        r->irq >= 16 || r->dma8 >= 4 || r->dma16 < 5 || r->dma16 >= 8)
        return false;
    unsigned channels = (1u << r->dma8) | (1u << r->dma16);
    if ((irqs & (1u << r->irq)) || (dma & channels))
        return false;
    for (size_t i = 0; i < device_count(); i++) {
        const kernel_device_t *d = device_at(i);
        if (!d->bus_data)
            continue;
        if (d->bus == DEVICE_BUS_ISA) {
            const isa_resources_t *other = d->bus_data;
            if (other->irq == r->irq || other->dma8 == r->dma8 || other->dma16 == r->dma16 ||
                (other->port < r->port + r->count && r->port < other->port + other->count))
                return false;
        } else if (d->bus == DEVICE_BUS_PCI && pci_conflict(d->bus_data, r))
            return false;
    }
    if (!device_register(name, DEVICE_BUS_ISA, r))
        return false;
    irqs |= 1u << r->irq;
    dma |= channels;
    return true;
}

void isa_publish(const char *cmdline, const void *nodes, size_t bytes)
{
    bool found = false;
    bool available = publish_nodes(nodes, bytes, &found);
    const char *arg = strstr(cmdline, " sb16=");
    if (!arg && !found)
        return;
    sb.use16 = true;
    if (arg) {
        arg += 6;
        sb.use16 = !strncmp(arg, "16", 2);
        if (!sb.use16 && *arg != '8')
            return;
        arg += sb.use16 ? 2 : 1;
        if (*arg && *arg != ' ')
            return;
    }
    if (!available || !reserve("isa:sb16", &sb)) {
        klog("[isa ] SB16 assignment unavailable\n");
        return;
    }
    klog("[isa ] SB16 %04x IRQ %u DMA %u/%u\n", sb.port, sb.irq, sb.dma8, sb.dma16);
}
