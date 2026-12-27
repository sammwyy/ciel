/* Minimal PCI configuration space access (mechanism #1). */
#ifndef CIEL_PCI_H
#define CIEL_PCI_H

#include <ciel/types.h>

typedef struct {
    uint8_t  bus, slot, func;
    uint16_t vendor_id, device_id;
    uint8_t  class_code, subclass, prog_if, revision;
    uint16_t command, status;
    uint8_t  header_type, irq_line, irq_pin;
} pci_device_t;

uint32_t pci_config_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
uint16_t pci_config_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
uint8_t  pci_config_read8(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void     pci_config_write32(uint8_t bus, uint8_t slot, uint8_t func,
                            uint8_t off, uint32_t value);
void     pci_config_write16(uint8_t bus, uint8_t slot, uint8_t func,
                            uint8_t off, uint16_t value);

/* Read base address register `bar` (0-5) with the flag bits masked off. */
uint32_t pci_bar(const pci_device_t *dev, int bar);
/* A port BAR whose whole register range fits in x86 I/O space. */
uint16_t pci_io_bar(const pci_device_t *dev, unsigned bar, size_t bytes);
/* Identity-mapped memory BAR; reject I/O, RAM and addresses above 4 GiB. */
volatile void *pci_mmio(const pci_device_t *dev, unsigned bar, size_t bytes);
bool     pci_enable_io(const pci_device_t *dev);
bool     pci_enable_memory(const pci_device_t *dev);
bool     pci_enable_bus_master(const pci_device_t *dev);

/* Find the nth device matching a class/subclass; returns false if absent. */
bool pci_find_class(uint8_t class_code, uint8_t subclass, int index,
                    pci_device_t *out);

#endif /* CIEL_PCI_H */
