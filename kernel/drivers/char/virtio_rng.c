#include <arch/io.h>
#include <ciel/device/driver.h>
#include <ciel/device/entropy.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <uapi/ciel/errors.h>
#include <uapi/ciel/session.h>

/* Transitional PCI device. One writable descriptor is always posted
 * unless the guest still has bytes from the previous completion. */
typedef struct {
    uint64_t address;
    uint32_t length;
    uint16_t flags, next;
} descriptor_t;

typedef struct {
    uint16_t flags, index;
    struct { uint32_t id, length; } entries[];
} used_t;

static struct {
    dma_buffer_t dma;
    uint16_t port, size, next;
    uint16_t *avail;
    used_t *used;
    unsigned char *data;
    unsigned ready;
} rng;

enum { POOL = 256 };

static void request(void)
{
    /* Rate-limited hosts may complete fewer than 32 bytes. Preserve the
     * unused prefix and post only the free suffix for the next transfer. */
    descriptor_t *desc = rng.dma.virt;
    uintptr_t offset = rng.data - (uint8_t *)rng.dma.virt + rng.ready;
    *desc = (descriptor_t){rng.dma.phys + offset, POOL - rng.ready, 2, 0};
    /* Every available ring slot contains head zero. */
    __atomic_store_n(rng.avail + 1, (uint16_t)(rng.next + 1), __ATOMIC_RELEASE);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    outw(rng.port + 16, 0);
}

int virtio_entropy(uint8_t seed[32])
{
    if (!rng.port)
        return CIEL_ERR_UNSUPPORTED;
    if (rng.ready < 32) {
        uint16_t done = __atomic_load_n(&rng.used->index, __ATOMIC_ACQUIRE);
        if (done == rng.next)
            return CIEL_AGAIN;
        unsigned slot = rng.next % rng.size;
        unsigned length = rng.used->entries[slot].length;
        if (done != (uint16_t)(rng.next + 1) || rng.used->entries[slot].id ||
            !length || length > POOL - rng.ready)
            return CIEL_ERR_IO;
        rng.next = done;
        rng.ready += length;
        if (rng.ready < 32) {
            request();
            return CIEL_AGAIN;
        }
    }
    rng.ready -= 32;
    memcpy(seed, rng.data + rng.ready, 32);
    memset(rng.data + rng.ready, 0, 32);
    if (rng.ready < 32)
        request();
    return 0;
}

static bool match(const kernel_device_t *device)
{
    const pci_device_t *p = device->bus_data;
    return p && p->vendor_id == 0x1af4 && p->device_id == 0x1005;
}

static bool probe(kernel_device_t *device)
{
    const pci_device_t *p = device->bus_data;
    uint32_t port = pci_bar(p, 0);
    if (rng.port || !port || port > 0xffe0 ||
        !(pci_config_read32(p->bus, p->slot, p->func, 0x10) & 1) ||
        !pci_enable_io(p) || !pci_enable_bus_master(p))
        return false;
    outb(port + 18, 0);
    outb(port + 18, 1);
    outb(port + 18, 3);
    outl(port + 4, 0);
    outw(port + 14, 0);
    unsigned count = inw(port + 12);
    if (!count || count > 1024 || (count & (count - 1)))
        return false;
    unsigned avail = count * sizeof(descriptor_t);
    unsigned used = ALIGN_UP(avail + 6 + 2 * count, PAGE_SIZE);
    unsigned data = ALIGN_UP(used + 6 + 8 * count, 64);
    if (!dma_alloc(&rng.dma, data + POOL))
        return false;
    dma_zero(&rng.dma);
    rng.port = port;
    rng.size = count;
    uint8_t *base = rng.dma.virt;
    rng.avail = (void *)(base + avail);
    rng.avail[0] = 1; /* no interrupts */
    rng.used = (void *)(base + used);
    rng.data = base + data;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    outl(port + 8, rng.dma.phys >> 12);
    outb(port + 18, 7);
    request();
    klog("[rng ] VirtIO entropy source ready\n");
    return true;
}

static void detach(kernel_device_t *device)
{
    UNUSED(device);
    outb(rng.port + 18, 0);
    dma_zero(&rng.dma);
    dma_free(&rng.dma);
    memset(&rng, 0, sizeof(rng));
}

static kernel_driver_t virtio_rng = {
    .name = "virtio-rng", .bus = DEVICE_BUS_PCI,
    .match = match, .probe = probe, .remove = detach,
};
REGISTER_DRIVER(virtio_rng);
