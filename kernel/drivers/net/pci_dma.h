#ifndef CIEL_NET_PCI_DMA_H
#define CIEL_NET_PCI_DMA_H

#include <ciel/device/pci.h>
#include <ciel/mm/dma.h>

/* Once descriptor addresses have reached the adapter, never restore a
 * firmware bus-master bit over freed rings. Keep the allocation on a
 * failed readback so a subsequent probe cannot recycle those pages. */
static inline void retire_rings(const pci_device_t *p, dma_buffer_t *buffer)
{
    pci_config_write16(p->bus, p->slot, p->func, 4, p->command & ~4u);
    if (!(pci_config_read16(p->bus, p->slot, p->func, 4) & 4))
        dma_free(buffer);
}

#endif
