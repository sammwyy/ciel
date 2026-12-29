/* VirtualBox HGSMI/VBVA, one display. The last 64 KiB of VRAM hold
 * adapter information; put a 64 KiB damage ring immediately below it. */
#include <arch/io.h>
#include <ciel/device/driver.h>
#include <ciel/gfx/dispi.h>

enum {
    PORT = 0x3d0, CHANNEL = 2, QUERY = 1, VIEW = 3, FLUSH = 5, SCREEN = 6, ENABLE = 7,
    BLOCK = 65536, RECORDS = 64, ON = 1, OFF = 2, EXTENDED = 4, ABSOLUTE = 8
};

typedef struct {
    uint32_t events, orders, read, write, length[RECORDS];
    uint32_t first, next, threshold, capacity;
    uint16_t data[];
} ring_t;

enum { CAPACITY = BLOCK - sizeof(ring_t) };
_Static_assert(sizeof(ring_t) == 288 && CAPACITY % 8 == 0, "VBVA layout");
static volatile ring_t *ring;
static volatile uint32_t *command;
static unsigned offset, next, pos;

/* HGSMI single-message checksum covers offset, header and reserved tail
 * word, not the payload that the host may modify synchronously. */
static void send(unsigned op, const uint32_t *args, unsigned words)
{
    uint32_t header[] = {offset, words * 4, (op << 16) | (CHANNEL << 8), 0, 0, 0};
    uint32_t hash = 0;
    for (unsigned i = 0; i < sizeof(header); i++) {
        hash += ((uint8_t *)header)[i];
        hash += hash << 10;
        hash ^= hash >> 6;
    }
    hash += hash << 3;
    hash ^= hash >> 11;
    hash += hash << 15;
    for (unsigned i = 0; i < 4; i++)
        command[i] = header[1 + i];
    for (unsigned i = 0; i < words; i++)
        command[4 + i] = args[i];
    command[4 + words] = 0;
    command[5 + words] = hash;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    outl(PORT, offset);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}

static bool configure(unsigned state)
{
    uint32_t args[] = {state | EXTENDED | ABSOLUTE, offset - BLOCK, UINT32_MAX, 0};
    send(ENABLE, args, ARRAY_SIZE(args));
    return (int32_t)command[6] >= 0;
}

static void vbva_stop(void)
{
    if (ring) {
        configure(OFF);
        ring = NULL;
    }
}

static bool vbva_start(uintptr_t base, unsigned bytes, unsigned width, unsigned height,
                unsigned pitch, unsigned bpp)
{
    if (bytes < 2 * BLOCK || bytes > 64 * 1024 * 1024 || !pitch ||
        height > (bytes - 2 * BLOCK) / pitch)
        return false;
    offset = bytes - BLOCK;
    command = (volatile uint32_t *)(base + offset);
    send(QUERY, (uint32_t[]){0, UINT32_MAX}, 2);
    if (!command[5] || command[5] > 64)
        return false;
    send(VIEW, (uint32_t[]){0, 0, offset, offset - BLOCK}, 4);
    send(SCREEN, (uint32_t[]){0, 0, 0, 0, pitch, width, height, bpp | (1u << 16)}, 8);
    ring = (volatile ring_t *)(base + offset - BLOCK);
    *ring = (ring_t){.threshold = 256, .capacity = CAPACITY};
    next = pos = 0;
    if (!configure(ON) || !(ring->events & ON)) {
        vbva_stop();
        return false;
    }
    klog("[vbva] damage ring enabled for %ux%u\n", width, height);
    return true;
}

static bool vbva_update(const rect_t *areas, size_t count)
{
    if (!ring)
        return false;
    for (size_t i = 0; i < count; i++) {
        unsigned after = (next + 1) % RECORDS;
        unsigned write = (pos + 8) % CAPACITY;
        if (!(ring->events & ON) || ring->first >= RECORDS || ring->read >= CAPACITY ||
            ring->first == after || ring->read == write) {
            vbva_stop();
            scanout_stats.fallbacks++;
            klog("[vbva] returning to DISPI write tracking\n");
            return false;
        }
        volatile uint16_t *p = ring->data + pos / 2;
        p[0] = areas[i].x;
        p[1] = areas[i].y;
        p[2] = areas[i].w;
        p[3] = areas[i].h;
        ring->write = pos = write;
        ring->length[next] = 8;
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        ring->next = next = after;
    }
    send(FLUSH, (uint32_t[]){0}, 1);
    return true;
}

static bool match(const kernel_device_t *dev)
{
    const pci_device_t *p = dev->bus_data;
    return p->vendor_id == 0x80ee && p->device_id == 0xbeef && p->class_code == 3 && !p->subclass;
}

static bool bind(kernel_device_t *dev)
{
    static const display_updates_t ops = {vbva_start, vbva_stop, vbva_update};
    return dispi_attach(dev->bus_data, NULL, &ops);
}

static kernel_driver_t driver = {
    .name = "vbva", .bus = DEVICE_BUS_PCI, .match = match, .probe = bind
};
DEVICE_MODULE(driver, INIT_DRIVERS);
