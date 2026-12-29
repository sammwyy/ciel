/* Legacy descriptor mode shared by 8254x and the separate 82574 module. */

#include <arch/platform.h>
#include <ciel/mm/dma.h>
#include <ciel/device/driver.h>
#include "e1000.h"
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include <ciel/core/module.h>
#include <ciel/device/pci.h>
#include <ciel/lib/string.h>

#ifdef CIEL_82574
#define DRIVER_NAME "e1000e"
enum { EERD_SHIFT = 2, EERD_DONE = 2 };
#else
#define DRIVER_NAME "e1000"
enum { EERD_SHIFT = 8, EERD_DONE = 16 };
#endif

typedef struct PACKED {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t status;
    uint8_t errors;
    uint16_t special;
} e1000_rx_desc_t;

typedef struct PACKED {
    uint64_t addr;
    uint16_t length;
    uint8_t checksum;
    uint8_t command;
    uint8_t status;
    uint8_t checksum_start;
    uint16_t special;
} e1000_tx_desc_t;

typedef struct {
    pci_device_t pci;
    volatile uint8_t *mmio;
    dma_buffer_t rx_desc_dma, tx_desc_dma;
    dma_buffer_t rx_buffers[RX_COUNT / 2];
    dma_buffer_t tx_buffers[TX_COUNT / 2];
    e1000_rx_desc_t *rx_desc;
    e1000_tx_desc_t *tx_desc;
    uint16_t rx_next, tx_next;
    uint8_t mac[6];
    bool ready;
} e1000_state_t;

static e1000_state_t *adapter;
#define nic (*adapter)

static inline uint32_t reg_read(uint32_t reg)
{
    return *(volatile uint32_t *)(nic.mmio + reg);
}

static inline void reg_write(uint32_t reg, uint32_t value)
{
    *(volatile uint32_t *)(nic.mmio + reg) = value;
}

static bool eeprom_read(uint8_t address, uint16_t *word)
{
    reg_write(REG_EERD, 1u | ((uint32_t)address << EERD_SHIFT));
    for (volatile uint32_t i = 0; i < 100000; i++) {
        uint32_t value = reg_read(REG_EERD);
        if (value & EERD_DONE) {
            *word = value >> 16;
            return true;
        }
    }
    return false;
}

static bool e1000_match(const kernel_device_t *device)
{
    if (!device || device->bus != DEVICE_BUS_PCI)
        return false;
    const pci_device_t *pci = (const pci_device_t *)device->bus_data;
    if (!pci || pci->vendor_id != E1000_VENDOR || pci->class_code != 2 || pci->subclass)
        return false;
#ifdef CIEL_82574
    return pci->device_id == 0x10d3;
#else
    return pci->device_id == E1000_DEVICE || pci->device_id == E1000_82545EM ||
           pci->device_id == 0x100c;
#endif
}

static bool phy_read(unsigned reg, uint16_t *word)
{
    reg_write(0x20, (2u << 26) | (1u << 21) | (reg << 16));
    for (unsigned i = 0; i < 10000; i++) {
        unsigned mdi = reg_read(0x20);
        if (mdi & (1 << 28)) {
            *word = mdi;
            return !(mdi & (1 << 30));
        }
    }
    return false;
}

static bool prepare_adapter(kernel_device_t *device)
{
    const pci_device_t *pci = (const pci_device_t *)device->bus_data;
    memset(&nic, 0, sizeof(nic));
    nic.pci = *pci;
    nic.mmio = pci_mmio(pci, 0, 128 * 1024);
    if (!nic.mmio || !pci_enable_bus_master(pci)) {
        klog("[e1000] PCI command setup failed\n");
        return false;
    }
    reg_write(REG_IMC, 0xffffffff);
    reg_write(REG_CTRL, reg_read(REG_CTRL) | CTRL_RST);
    for (volatile uint32_t i = 0; i < 100000; i++)
        if (!(reg_read(REG_CTRL) & CTRL_RST))
            break;
    if (reg_read(REG_CTRL) & CTRL_RST)
        return false;
    timer_sleep(5);
    reg_write(REG_IMC, 0xFFFFFFFFu);
#ifdef CIEL_82574
    reg_write(0x5008, reg_read(0x5008) & ~(1u << 15)); /* RFCTL.EXSTEN */
    reg_write(0x18, reg_read(0x18) | (1u << 28)); /* CTRL_EXT.DRV_LOAD */
#endif
    reg_write(REG_CTRL, reg_read(REG_CTRL) | CTRL_SLU);

    uint32_t ral = reg_read(REG_RAL);
    uint32_t rah = reg_read(REG_RAH);
    nic.mac[0] = (uint8_t)ral;
    nic.mac[1] = (uint8_t)(ral >> 8);
    nic.mac[2] = (uint8_t)(ral >> 16);
    nic.mac[3] = (uint8_t)(ral >> 24);
    nic.mac[4] = (uint8_t)rah;
    nic.mac[5] = (uint8_t)(rah >> 8);
    uint16_t rom[3], status;
    bool valid = eeprom_read(0, rom) && eeprom_read(1, rom + 1) && eeprom_read(2, rom + 2);
    if (!(rah & 0x80000000u) || (ral & 1) || !(ral | (rah & 0xffff))) {
        if (!valid || (rom[0] & 1) || !(rom[0] | rom[1] | rom[2]))
            return false;
        memcpy(nic.mac, rom, sizeof(rom));
    }
    bool phy = phy_read(1, &status) && status && status != 0xffff;
    klog("[%s] EEPROM %s, PHY %04x\n", DRIVER_NAME, valid ? "read" : "unavailable",
         phy ? status : 0);

    /* Reset clears the receive address table; restore the EEPROM MAC. */
    reg_write(REG_RAL, (uint32_t)nic.mac[0] |
                       ((uint32_t)nic.mac[1] << 8) |
                       ((uint32_t)nic.mac[2] << 16) |
                       ((uint32_t)nic.mac[3] << 24));
    reg_write(REG_RAH, (uint32_t)nic.mac[4] |
                       ((uint32_t)nic.mac[5] << 8) | 0x80000000u);
    /* Receive the EUI-64 solicited-node group without promiscuous multicast. */
    reg_write(REG_RAL + 8, 0x00ff3333u | ((uint32_t)nic.mac[3] << 24));
    reg_write(REG_RAH + 8, nic.mac[4] | ((uint32_t)nic.mac[5] << 8) | 0x80000000u);
    /* IPv6 all-nodes group (router advertisements and duplicate detection). */
    reg_write(REG_RAL + 16, 0x00003333u);
    reg_write(REG_RAH + 16, 0x80000100u);

    if (!dma_alloc(&nic.rx_desc_dma, sizeof(e1000_rx_desc_t) * RX_COUNT) ||
        !dma_alloc(&nic.tx_desc_dma, sizeof(e1000_tx_desc_t) * TX_COUNT)) {
        klog("[e1000] descriptor DMA allocation failed\n");
        return false;
    }
    nic.rx_desc = (e1000_rx_desc_t *)nic.rx_desc_dma.virt;
    nic.tx_desc = (e1000_tx_desc_t *)nic.tx_desc_dma.virt;
    dma_zero(&nic.rx_desc_dma);
    dma_zero(&nic.tx_desc_dma);

    for (int i = 0; i < RX_COUNT; i++) {
        if (!(i & 1) && !dma_alloc(&nic.rx_buffers[i / 2], PAGE_SIZE)) {
            klog("[e1000] RX buffer DMA allocation failed at %u\n", i);
            return false;
        }
        nic.rx_desc[i].addr = nic.rx_buffers[i / 2].phys + (i & 1) * BUFFER_SIZE;
        nic.rx_desc[i].status = 0;
    }
    for (int i = 0; i < TX_COUNT; i++) {
        if (!(i & 1) && !dma_alloc(&nic.tx_buffers[i / 2], PAGE_SIZE)) {
            klog("[e1000] TX buffer DMA allocation failed at %u\n", i);
            return false;
        }
        nic.tx_desc[i].addr = nic.tx_buffers[i / 2].phys + (i & 1) * BUFFER_SIZE;
        nic.tx_desc[i].status = TX_STATUS_DD;
    }

    reg_write(REG_RDBAL, (uint32_t)nic.rx_desc_dma.phys);
    reg_write(REG_RDBAH, 0);
    reg_write(REG_RDLEN, sizeof(e1000_rx_desc_t) * RX_COUNT);
    reg_write(REG_RDH, 0);
    reg_write(REG_RDT, RX_COUNT - 1);
    reg_write(REG_TDBAL, (uint32_t)nic.tx_desc_dma.phys);
    reg_write(REG_TDBAH, 0);
    reg_write(REG_TDLEN, sizeof(e1000_tx_desc_t) * TX_COUNT);
    reg_write(REG_TDH, 0);
    reg_write(REG_TDT, 0);
    reg_write(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC |
                         RCTL_BSIZE_2048);
    reg_write(REG_TCTL, TCTL_EN | TCTL_PSP | (0x10u << 4) |
                         (0x40u << 12) | 0x01000000u);
    reg_write(REG_TIPG, 10 | (8u << 10) | (6u << 20));
    nic.rx_next = 0;
    nic.tx_next = 0;
    nic.ready = true;
    klog("[%s] %02x:%02x:%02x:%02x:%02x:%02x ready\n", DRIVER_NAME,
         nic.mac[0], nic.mac[1], nic.mac[2], nic.mac[3], nic.mac[4], nic.mac[5]);
    return true;
}

static bool e1000_probe(kernel_device_t *device)
{
    /* The network stack owns one interface. Never reset an already bound
     * adapter on seeing another matching PCI function. */
    if (adapter || ethernet_available() || !(adapter = kcalloc(1, sizeof(*adapter))))
        return false;
    if (prepare_adapter(device))
        return true;
    for (unsigned i = 0; i < ARRAY_SIZE(nic.rx_buffers); i++)
        dma_free(&nic.rx_buffers[i]);
    for (unsigned i = 0; i < ARRAY_SIZE(nic.tx_buffers); i++)
        dma_free(&nic.tx_buffers[i]);
    dma_free(&nic.rx_desc_dma);
    dma_free(&nic.tx_desc_dma);
    kfree(adapter);
    adapter = NULL;
    return false;
}

static void e1000_remove(kernel_device_t *device)
{
    UNUSED(device);
    nic.ready = false;
}

static kernel_driver_t e1000_driver = {
    .name = DRIVER_NAME,
    .bus = DEVICE_BUS_PCI,
    .match = e1000_match,
    .probe = e1000_probe,
    .remove = e1000_remove,
};

static bool e1000_available(void) { return adapter && nic.ready; }

static const uint8_t *e1000_mac(void) { return nic.mac; }

static bool e1000_send(const void *data, size_t length)
{
    if (!e1000_available() || !data || length == 0 || length > BUFFER_SIZE)
        return false;
    uint16_t index = nic.tx_next;
    e1000_tx_desc_t *desc = &nic.tx_desc[index];
    if (!(__atomic_load_n(&desc->status, __ATOMIC_ACQUIRE) & TX_STATUS_DD))
        return false;
    memcpy((uint8_t *)nic.tx_buffers[index / 2].virt + (index & 1) * BUFFER_SIZE, data, length);
    desc->length = (uint16_t)length;
    desc->command = TX_CMD_EOP | TX_CMD_IFCS | TX_CMD_RS;
    __atomic_store_n(&desc->status, 0, __ATOMIC_RELEASE);
    nic.tx_next = (uint16_t)((index + 1) % TX_COUNT);
    reg_write(REG_TDT, nic.tx_next);
    /* Some QEMU e1000 revisions kick the queue on a TCTL write as well. */
    reg_write(REG_TCTL, reg_read(REG_TCTL));
    return true;
}

static size_t e1000_receive(void *data, size_t capacity)
{
    if (!e1000_available() || !data || capacity == 0)
        return 0;
    e1000_rx_desc_t *desc = &nic.rx_desc[nic.rx_next];
    uint8_t status = __atomic_load_n(&desc->status, __ATOMIC_ACQUIRE);
    if (!(status & 1))
        return 0;
    size_t length = desc->length;
    if (!(status & 2) || (desc->errors & 0x97) || length > BUFFER_SIZE || length > capacity)
        length = 0;
    unsigned index = nic.rx_next;
    memcpy(data, (uint8_t *)nic.rx_buffers[index / 2].virt + (index & 1) * BUFFER_SIZE, length);
    __atomic_store_n(&desc->status, 0, __ATOMIC_RELEASE);
    uint16_t old = nic.rx_next;
    nic.rx_next = (uint16_t)((old + 1) % RX_COUNT);
    reg_write(REG_RDT, old);
    return length;
}

static const ethernet_backend_t backend = {
    e1000_available, e1000_mac, e1000_send, e1000_receive
};

#ifdef CIEL_MODULE
static bool start(void)
{
    if (!driver_register(&e1000_driver) || !e1000_available())
        return false;
    ethernet_attach(&backend);
    return true;
}

static void rollback(void)
{
    driver_unregister(&e1000_driver);
}

const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, start, rollback};
#else
static void register_e1000(void)
{
    if (driver_register(&e1000_driver))
        ethernet_attach(&backend);
}
INITCALL(INIT_DRIVERS, register_e1000);
#endif
