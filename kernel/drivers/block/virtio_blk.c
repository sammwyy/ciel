/*
 * Minimal synchronous driver for the transitional PCI VirtIO block device.
 * It uses one legacy virtqueue and 512-byte requests, which is enough to
 * reuse the filesystem stack without introducing a scheduler dependency.
 */

#include "virtio_blk.h"
#include <ciel/fs/block.h>
#include <ciel/mm/dma.h>
#include <ciel/device/driver.h>
#include <ciel/kernel.h>
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/device/pci.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

typedef struct PACKED {
    uint64_t address;
    uint32_t length;
    uint16_t flags;
    uint16_t next;
} virtio_desc_t;

typedef struct {
    uint16_t flags;
    uint16_t index;
    uint16_t ring[];
} virtio_avail_t;

typedef struct PACKED {
    uint32_t index;
    uint32_t length;
} virtio_used_elem_t;

typedef struct {
    uint16_t flags;
    uint16_t index;
    virtio_used_elem_t ring[];
} virtio_used_t;

_Static_assert(sizeof(virtio_avail_t) == 4 && sizeof(virtio_used_t) == 4,
               "legacy split ring headers");

typedef struct PACKED {
    uint32_t type;
    uint32_t reserved;
    uint64_t sector;
} virtio_request_t;

typedef struct {
    uint16_t io;
    pci_device_t pci;
    dma_buffer_t queue_dma;
    dma_buffer_t request_dma;
    virtio_desc_t *descs;
    virtio_avail_t *avail;
    virtio_used_t *used;
    virtio_request_t *request;
    uint8_t *data;
    uint8_t *status;
    uint16_t last_used;
    uint16_t queue_size;
    block_device_t block;
    bool ready;
} virtio_state_t;

static virtio_state_t state;

static bool virtio_match(const kernel_device_t *device)
{
    if (!device || device->bus != DEVICE_BUS_PCI)
        return false;
    const pci_device_t *pci = device->bus_data;
    return pci && pci->vendor_id == VIRTIO_VENDOR &&
           pci->device_id == VIRTIO_BLK_LEGACY;
}

static void virtio_status(uint8_t status)
{
    outb((uint16_t)(state.io + 0x12), status);
}

/* Coherent x86 DMA: acquire/release order the aligned indices against
 * ring and payload accesses. Only one chain (head zero) is in flight. */
static bool virtio_wait_used(void)
{
    /* An fsync can outlive a million PAUSEs under KVM. Also bound
     * early-boot and IRQ-masked waits where ticks cannot advance. */
    uint64_t start = timer_ticks();
    for (uint32_t i = 0; i < (128u << 20); i++) {
        uint16_t used = __atomic_load_n(&state.used->index, __ATOMIC_ACQUIRE);
        if (used != state.last_used) {
            if (used != (uint16_t)(state.last_used + 1) ||
                state.used->ring[state.last_used % state.queue_size].index != 0)
                return false;
            state.last_used = used;
            return true;
        }
        if (!(i & 4095) && timer_ticks() - start >= VIRTIO_TIMEOUT_MS)
            break;
        __asm__ volatile("pause");
    }
    return false;
}

static bool virtio_request(bool write, uint64_t sector, void *buffer)
{
    if (!state.ready || state.block.removed)
        return false;

    state.request->type = !buffer ? 4 : write ? 1 : 0;
    state.request->reserved = 0;
    state.request->sector = sector;
    *state.status = 0xFF;

    state.descs[0] = (virtio_desc_t){ state.request_dma.phys,
                                      sizeof(virtio_request_t),
                                      VIRTIO_DESC_F_NEXT, 1 };
    state.descs[1] = (virtio_desc_t){ state.request_dma.phys + 64,
                                      BLOCK_SECTOR_SIZE,
                                      (uint16_t)(VIRTIO_DESC_F_NEXT |
                                                 (write ? 0 : VIRTIO_DESC_F_WRITE)),
                                      2 };
    state.descs[2] = (virtio_desc_t){ state.request_dma.phys + 576, 1,
                                      VIRTIO_DESC_F_WRITE, 0 };
    if (!buffer)
        state.descs[0].next = 2;
    else if (write)
        memcpy(state.data, buffer, BLOCK_SECTOR_SIZE);

    uint16_t next = state.last_used;
    state.avail->ring[next % state.queue_size] = 0;
    __atomic_store_n(&state.avail->index, (uint16_t)(next + 1), __ATOMIC_RELEASE);
    /* Publish the index before the port-I/O doorbell, even on pre-SSE PCs. */
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    outw((uint16_t)(state.io + 0x10), 0);

    if (!virtio_wait_used()) {
        klog("[virt] %s on %s, request %u used %u expected %u; taking device offline\n",
             state.used->index == state.last_used ? "timeout" : "invalid completion",
             state.block.name, state.request->type, state.used->index, (uint16_t)(next + 1));
        block_remove(&state.block);
        return false;
    }
    if (*state.status != 0)
        return false;
    if (!write && buffer)
        memcpy(buffer, state.data, BLOCK_SECTOR_SIZE);
    return true;
}

static bool virtio_read(block_device_t *device, uint64_t lba, void *buffer,
                        uint32_t sectors)
{
    if (!device || !buffer || lba + sectors > device->sector_count ||
        lba + sectors < lba)
        return false;
    uint8_t *out = buffer;
    while (sectors--)
        if (!virtio_request(false, lba++, out))
            return false;
        else
            out += BLOCK_SECTOR_SIZE;
    return true;
}

static bool virtio_write(block_device_t *device, uint64_t lba,
                         const void *buffer, uint32_t sectors)
{
    if (!device || !buffer || lba + sectors > device->sector_count ||
        lba + sectors < lba)
        return false;
    const uint8_t *in = buffer;
    while (sectors--)
        if (!virtio_request(true, lba++, (void *)in))
            return false;
        else
            in += BLOCK_SECTOR_SIZE;
    return true;
}

static bool virtio_flush(block_device_t *device)
{
    return virtio_request(false, 0, NULL);
}

static void virtio_remove(kernel_device_t *device);

static bool virtio_probe(kernel_device_t *device)
{
    if (state.ready || state.block.refs)
        return false;
    const pci_device_t *pci = device->bus_data;
    memset(&state, 0, sizeof(state));
    state.pci = *pci;
    uint32_t bar = pci_bar(pci, 0);
    if (!bar || !(pci_config_read32(pci->bus, pci->slot, pci->func, 0x10) & 1) ||
        !pci_enable_io(pci) || !pci_enable_bus_master(pci))
        return false;
    state.io = (uint16_t)bar;

    virtio_status(0);
    virtio_status(VIRTIO_STATUS_ACK);
    virtio_status(VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER);
    uint32_t features = inl(state.io);
    outl((uint16_t)(state.io + 0x04), features & ((1u << 5) | (1u << 9)));
    outw((uint16_t)(state.io + 0x0E), 0);
    uint16_t queue_size = inw((uint16_t)(state.io + 0x0C));
    if (queue_size < 3 || queue_size > 1024 || (queue_size & (queue_size - 1)))
        return false;
    /* Legacy devices fix the ring size. Even with one outstanding request,
     * the available and used rings must follow the full descriptor table. */
    state.queue_size = queue_size;
    size_t avail = queue_size * sizeof(virtio_desc_t);
    /* Include the trailing event word in each ring's allocation. */
    size_t used = ALIGN_UP(avail + sizeof(virtio_avail_t) +
                           (queue_size + 1u) * sizeof(uint16_t), PAGE_SIZE);

    uint64_t capacity = (uint64_t)inl((uint16_t)(state.io + 0x14)) |
                        ((uint64_t)inl((uint16_t)(state.io + 0x18)) << 32);
    if (capacity == 0)
        return false;

    if (!dma_alloc(&state.queue_dma, used + sizeof(virtio_used_t) +
                   queue_size * sizeof(virtio_used_elem_t) + sizeof(uint16_t)))
        return false;
    if (!dma_alloc(&state.request_dma, VIRTIO_REQUEST_BYTES)) {
        dma_free(&state.queue_dma);
        return false;
    }
    dma_zero(&state.queue_dma);
    dma_zero(&state.request_dma);
    state.descs = state.queue_dma.virt;
    state.avail = (void *)((uintptr_t)state.queue_dma.virt + avail);
    state.avail->flags = 1; /* polling, no interrupts */
    state.used = (void *)((uintptr_t)state.queue_dma.virt + used);
    state.request = state.request_dma.virt;
    state.data = (uint8_t *)state.request_dma.virt + 64;
    state.status = (uint8_t *)state.request_dma.virt + 576;

    __atomic_thread_fence(__ATOMIC_RELEASE);
    outl((uint16_t)(state.io + 0x08), (uint32_t)(state.queue_dma.phys >> 12));
    state.block.sector_count = capacity;
    state.block.sector_size = BLOCK_SECTOR_SIZE;
    state.block.read_only = (features & (1u << 5)) != 0;
    if (features & (1u << 9))
        state.block.flush = virtio_flush;
    state.block.private_data = &state;
    state.block.read = virtio_read;
    state.block.write = virtio_write;
    ksnprintf(state.block.name, sizeof(state.block.name), "virtio0");
    state.ready = true;
    virtio_status(VIRTIO_STATUS_ACK | VIRTIO_STATUS_DRIVER |
                  VIRTIO_STATUS_DRIVER_OK);
    if (!block_device_register(&state.block)) {
        virtio_remove(device);
        return false;
    }
    klog("[virt] %s ready: queue=%u sectors=%llu\n", state.block.name,
         (unsigned)queue_size, (unsigned long long)capacity);
    return true;
}

static void virtio_remove(kernel_device_t *device)
{
    UNUSED(device);
    block_remove(&state.block);
    state.ready = false;
    virtio_status(0);
    dma_free(&state.queue_dma);
    dma_free(&state.request_dma);
}

static kernel_driver_t virtio_blk_driver = {
    .name = "virtio-blk",
    .bus = DEVICE_BUS_PCI,
    .match = virtio_match,
    .probe = virtio_probe,
    .remove = virtio_remove,
};

REGISTER_DRIVER(virtio_blk_driver);
