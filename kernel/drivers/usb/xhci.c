/* xHCI root ports, single interrupter polled from the BSP. Commands and
 * bulk transfers are synchronous; HID interrupt TRBs stay queued. */
#include "host.h"
#include <arch/platform.h>
#include <ciel/mm/dma.h>
#include <ciel/mm/heap.h>
#include <ciel/lib/string.h>

enum {
    TRBS = 64, MAX_SLOTS = 32, CYCLE = 1, IOC = 32, IMMEDIATE = 64, DIR_IN = 1 << 16,
    NORMAL = 1, SETUP = 2, DATA = 3, STATUS = 4, LINK = 6,
    ENABLE_SLOT = 9, DISABLE_SLOT = 10, ADDRESS = 11, CONFIGURE = 12, EVALUATE = 13,
    RESET_EP = 14, SET_DEQUEUE = 16, STALL = 6,
    TRANSFER_EVENT = 32, COMMAND_EVENT = 33, SUCCESS = 1, SHORT = 13,
    FRAME_SIZE = 2048, ISP = 4
};

typedef struct { uint32_t low, high, length, control; } trb_t;
typedef struct {
    trb_t *base;
    unsigned index, cycle;
} ring_t;

typedef struct xhci xhci_t;
typedef struct {
    usb_device_t usb;
    xhci_t *hc;
    unsigned slot;
    dma_buffer_t memory;
    ring_t control, in, out;
    uintptr_t pending, transmitting;
    uint64_t deadline;
    int received;
    bool failed;
} slot_t;

struct xhci {
    volatile uint32_t *op, *doorbell, *intr;
    unsigned stride, count;
    dma_buffer_t memory, scratch;
    uint64_t *dcbaa;
    uint32_t *input;
    ring_t commands, events;
    slot_t *slots[MAX_SLOTS + 1];
    unsigned ports;
    uint8_t seen[256];
    bool failed;
};

static bool wait_mask(volatile uint32_t *p, unsigned mask, unsigned value)
{
    for (unsigned i = 0; i < 1000000; i++)
        if ((*p & mask) == value)
            return true;
    return false;
}

static void write_address(volatile uint32_t *p, uintptr_t value)
{
    p[0] = value;
    p[1] = 0;
}

static uintptr_t enqueue(ring_t *ring, uint32_t lo, uint32_t hi, unsigned length,
                         unsigned type, unsigned flags)
{
    trb_t *t = &ring->base[ring->index++];
    t->low = lo;
    t->high = hi;
    t->length = length;
    __atomic_store_n(&t->control, (type << 10) | flags | ring->cycle, __ATOMIC_RELEASE);
    if (ring->index == TRBS - 1) {
        trb_t *link = t + 1;
        link->low = (uintptr_t)ring->base;
        __atomic_store_n(&link->control, (LINK << 10) | 2 | ring->cycle, __ATOMIC_RELEASE);
        ring->cycle ^= CYCLE;
        ring->index = 0;
    }
    return (uintptr_t)t;
}

static bool event(xhci_t *h, trb_t *value)
{
    ring_t *r = &h->events;
    trb_t *t = &r->base[r->index];
    if ((__atomic_load_n(&t->control, __ATOMIC_ACQUIRE) & CYCLE) != r->cycle)
        return false;
    *value = *t;
    if (++r->index == TRBS) {
        r->index = 0;
        r->cycle ^= CYCLE;
    }
    write_address(h->intr + 6, (uintptr_t)&r->base[r->index] | 8);
    return true;
}

static unsigned kind(const trb_t *t)
{
    return (t->control >> 10) & 63;
}

static void dispatch(xhci_t *h, trb_t t)
{
    unsigned slot = t.control >> 24;
    if (kind(&t) != TRANSFER_EVENT || slot > h->count)
        return;
    slot_t *s = h->slots[slot];
    if (!s)
        return;
    unsigned code = t.length >> 24, left = t.length & 0xffffff;
    if (s->transmitting && t.low == s->transmitting) {
        s->transmitting = 0;
        if (code != SUCCESS || left)
            s->failed = true;
        return;
    }
    if (!s->pending || s->pending != t.low)
        return;
    unsigned size = s->usb.network ? FRAME_SIZE : s->usb.in.packet;
    s->received = (code == SUCCESS || code == SHORT) && left <= size ? (int)(size - left) : -1;
    s->pending = 0;
}

static void ring(xhci_t *h, unsigned slot, unsigned target)
{
    __atomic_thread_fence(__ATOMIC_RELEASE);
    h->doorbell[slot] = target;
}

static int wait_event(xhci_t *h, unsigned slot, unsigned target, uintptr_t trb)
{
    if (h->failed)
        return -1;
    ring(h, slot, target);
    for (unsigned i = 0; i < 2000000; i++) {
        trb_t t;
        if (!event(h, &t)) {
            __asm__ volatile("pause");
            continue;
        }
        unsigned code = t.length >> 24;
        if ((!slot && kind(&t) == COMMAND_EVENT && t.low == trb) ||
            (slot && kind(&t) == TRANSFER_EVENT && t.control >> 24 == slot &&
             ((t.control >> 16) & 31) == target && (t.low == trb || code != SUCCESS))) {
            if (code == SUCCESS)
                return t.control >> 24;
            klog("[xhci] completion %u for slot %u endpoint %u\n", code, slot, target);
            return -(int)code - 1;
        }
        dispatch(h, t);
    }
    /* Do not recycle a ring or a bounce buffer still owned by hardware. */
    h->failed = true;
    h->op[0] &= ~1u;
    klog("[xhci] completion timeout, controller stopped\n");
    return -1;
}

static int command(xhci_t *h, unsigned type, unsigned slot, uintptr_t input)
{
    return wait_event(h, 0, 0, enqueue(&h->commands, input, 0, 0, type, slot << 24));
}

static bool connected(usb_device_t *d)
{
    slot_t *s = d->host;
    return !s->failed && !s->hc->failed &&
           (s->hc->op[256 + d->port * 4] & (3 | (1 << 17))) == 3;
}

static uint32_t *context(xhci_t *h, unsigned index)
{
    return h->input + (1 + index) * h->stride;
}

static void endpoint(slot_t *s, unsigned id, unsigned type, unsigned packet,
                     unsigned interval, ring_t *r)
{
    xhci_t *h = s->hc;
    h->input[1] |= 1u << id;
    uint32_t *ep = context(h, id);
    ep[0] = interval << 16;
    ep[1] = (packet << 16) | (type << 3) | (3 << 1);
    ep[2] = (uintptr_t)r->base | 1;
    ep[4] = packet | (type == 7 ? packet << 16 : 0);
}

static bool control(usb_device_t *d, usb_setup_t setup, void *buf)
{
    slot_t *s = d->host;
    xhci_t *h = s->hc;
    /* Keep EP0 away from a posted network RX and an in-flight TX. The
     * three transfer rings leave 1 KiB at the end of the second page. */
    uintptr_t data = s->memory.phys + (d->network ? 7168 : 8192);
    uint32_t words[2];
    memcpy(words, &setup, 8);
    bool in = setup.type & 128;
    if (!connected(d) || setup.length > (d->network ? 1024 : 4096))
        return false;
    if (!in && setup.length)
        memcpy((void *)data, buf, setup.length);
    enqueue(&s->control, words[0], words[1], 8, SETUP, IMMEDIATE |
            (setup.length ? (in ? 3u : 2u) << 16 : 0));
    if (setup.length)
        enqueue(&s->control, data, 0, setup.length, DATA, in ? DIR_IN : 0);
    uintptr_t last = enqueue(&s->control, 0, 0, 0, STATUS, IOC | (in ? 0 : DIR_IN));
    if (wait_event(h, s->slot, 1, last) < 0)
        return false;
    if (in && setup.length)
        memcpy(buf, (void *)data, setup.length);
    if (setup.value == 0x100 && setup.request == 6 && d->speed == 1) {
        unsigned packet = ((uint8_t *)buf)[7];
        if (packet != 8 && packet != 16 && packet != 32 && packet != 64)
            return false;
        if (packet != d->ep0) {
            memset(h->input, 0, 4096);
            h->input[1] = 2;
            context(h, 1)[1] = packet << 16;
            return command(h, EVALUATE, s->slot, (uintptr_t)h->input) > 0;
        }
    }
    return true;
}

static bool configure(usb_device_t *d)
{
    slot_t *s = d->host;
    xhci_t *h = s->hc;
    unsigned in = 2 * d->in.number + 1, out = 2 * d->out.number;
    memset(h->input, 0, 4096);
    h->input[1] = 1;
    uint32_t *slot = context(h, 0);
    slot[0] = (MAX(in, out) << 27) | (d->speed << 20);
    slot[1] = (d->port + 1) << 16;
    unsigned interval = 0;
    if (d->hid) {
        if (d->speed >= 3)
            interval = MIN(16u, (unsigned)d->in.interval) - 1;
        else {
            interval = 3;
            for (unsigned v = d->in.interval; v > 1; v >>= 1)
                interval++;
        }
    }
    endpoint(s, in, d->hid ? 7 : 6, d->in.packet, interval, &s->in);
    if (out)
        endpoint(s, out, 2, d->out.packet, 0, &s->out);
    return command(h, CONFIGURE, s->slot, (uintptr_t)h->input) > 0;
}

static bool bulk(usb_device_t *d, void *data, size_t length, bool in)
{
    slot_t *s = d->host;
    unsigned ep = in ? 2 * d->in.number + 1 : 2 * d->out.number;
    uintptr_t bounce = s->memory.phys + 8192;
    for (unsigned i = 0; i < length; i += 4096) {
        unsigned n = MIN(length - i, 4096u);
        if (!in)
            memcpy((void *)bounce, (uint8_t *)data + i, n);
        ring_t *r = in ? &s->in : &s->out;
        uintptr_t t = enqueue(r, bounce, 0, n, NORMAL, IOC);
        int result = wait_event(s->hc, s->slot, ep, t);
        if (result == -STALL - 1) {
            xhci_t *h = s->hc;
            unsigned flags = s->slot << 24 | ep << 16;
            uintptr_t dequeue = (uintptr_t)&r->base[r->index] | r->cycle;
            if (wait_event(h, 0, 0, enqueue(&h->commands, 0, 0, 0, RESET_EP, flags)) < 0 ||
                wait_event(h, 0, 0, enqueue(&h->commands, dequeue, 0, 0, SET_DEQUEUE, flags)) < 0)
                s->failed = true;
        }
        if (result < 0)
            return false;
        if (in)
            memcpy((uint8_t *)data + i, (void *)bounce, n);
    }
    return true;
}

/* Split the slot's bounce page into independent RX and TX halves. Only
 * the BSP consumes events; the pinned worker never waits on USB or NAKs. */
static int frame(usb_device_t *d, void *data, size_t length, bool in)
{
    slot_t *s = d->host;
    uintptr_t base = s->memory.phys + 8192;
    if (!connected(d))
        return 0;
    if (in) {
        if (s->received <= 0)
            return 0;
        unsigned n = s->received;
        s->received = 0;
        if (n > length)
            return 0;
        memcpy(data, (void *)base, n);
        return n;
    }
    if (s->transmitting || !length || length > FRAME_SIZE)
        return 0;
    memcpy((void *)(base + FRAME_SIZE), data, length);
    bool terminate = !(length % d->out.packet);
    s->transmitting = enqueue(&s->out, base + FRAME_SIZE, 0, length, NORMAL, terminate ? 0 : IOC);
    if (terminate)
        s->transmitting = enqueue(&s->out, 0, 0, 0, NORMAL, IOC);
    s->deadline = timer_ticks() + 2000;
    ring(s->hc, s->slot, 2 * d->out.number);
    return length;
}

static int poll(usb_device_t *d, uint8_t *report)
{
    slot_t *s = d->host;
    trb_t t;
    for (unsigned i = 0; i < TRBS && event(s->hc, &t); i++)
        dispatch(s->hc, t);
    if (d->network) {
        if (s->failed || s->received < 0 || (s->transmitting && timer_ticks() >= s->deadline))
            return -1;
        if (!s->pending && !s->received) {
            s->pending = enqueue(&s->in, s->memory.phys + 8192, 0, FRAME_SIZE, NORMAL, IOC | ISP);
            ring(s->hc, s->slot, 2 * d->in.number + 1);
        }
        return 0;
    }
    if (s->pending)
        return 0;
    int n = s->received;
    if (n < 0)
        return -1;
    uintptr_t addr = s->memory.phys + 8192;
    memcpy(report, (void *)addr, n);
    s->pending = enqueue(&s->in, addr, 0, d->in.packet, NORMAL, IOC);
    ring(s->hc, s->slot, 2 * d->in.number + 1);
    return n;
}

static void port_start(xhci_t *h, unsigned port)
{
    static const usb_ops_t ops = {"xhci", connected, control, configure, bulk, poll, frame, NULL};
    volatile uint32_t *reg = h->op + 256 + 4 * port;
    if (!(*reg & 1)) {
        h->seen[port] = false;
        return;
    }
    if (h->seen[port] && !(h->seen[port] == 2 && (*reg & (1 << 17))))
        return;
    h->seen[port] = true;
    *reg = (*reg & (1 << 9)) | (1 << 17);
    if (!(*reg & 2)) {
        *reg = (*reg & (1 << 9)) | 16;
        for (unsigned i = 0; i < 100 && (*reg & 16); i++)
            timer_sleep(2);
        timer_sleep(10);
    }
    unsigned speed = (*reg >> 10) & 15;
    if (!(*reg & 2) || !speed || speed > 4)
        return;
    int id = command(h, ENABLE_SLOT, 0, 0);
    if (id <= 0 || (unsigned)id > h->count || h->slots[id])
        return;
    slot_t *s = kcalloc(1, sizeof(*s));
    if (!s || !dma_alloc(&s->memory, 12288)) {
        kfree(s);
        command(h, DISABLE_SLOT, id, 0);
        return;
    }
    h->slots[id] = s;
    s->slot = id;
    s->hc = h;
    dma_zero(&s->memory);
    uintptr_t base = s->memory.phys;
    h->dcbaa[id] = base;
    s->control = (ring_t){(void *)(base + 4096), 0, 1};
    s->in = (ring_t){(void *)(base + 5120), 0, 1};
    s->out = (ring_t){(void *)(base + 6144), 0, 1};
    s->usb = (usb_device_t){.ops = &ops, .host = s, .port = port, .speed = speed,
                             .ep0 = speed == 4 ? 512 : speed == 3 ? 64 : 8};
    memset(h->input, 0, 4096);
    h->input[1] = 1;
    context(h, 0)[0] = (1 << 27) | (speed << 20);
    context(h, 0)[1] = (port + 1) << 16;
    endpoint(s, 1, 4, s->usb.ep0, 0, &s->control);
    if (command(h, ADDRESS, id, (uintptr_t)h->input) > 0 && usb_enumerate(&s->usb, 0))
        return;
    if (!h->failed && command(h, DISABLE_SLOT, id, 0) > 0) {
        h->slots[id] = NULL;
        h->dcbaa[id] = 0;
        dma_free(&s->memory);
        kfree(s);
    }
}

static void scan_ports(void *context)
{
    xhci_t *h = context;
    for (unsigned id = 1; !h->failed && id <= h->count; id++) {
        slot_t *s = h->slots[id];
        if (!s || !s->usb.offline || command(h, DISABLE_SLOT, id, 0) <= 0)
            continue;
        h->slots[id] = NULL;
        h->dcbaa[id] = 0;
        /* A rejected communications device must not be re-enumerated
         * every scan. Wait for a real connect change. */
        h->seen[s->usb.port] = s->usb.network ? 2 : 0;
        dma_free(&s->memory);
        kfree(s);
    }
    for (unsigned i = 0; !h->failed && i < h->ports; i++)
        port_start(h, i);
}

static bool ownership(volatile uint32_t *cap)
{
    unsigned offset = cap[4] >> 16;
    for (unsigned i = 0; offset && offset < 16383 && i < 64; i++) {
        volatile uint32_t *p = cap + offset;
        if ((*p & 255) == 1) {
            *p |= 1 << 24;
            for (int j = 0; j < 100 && (*p & (1 << 16)); j++)
                timer_sleep(10);
            if (*p & (1 << 16))
                return false;
            p[1] = 0;
            return true;
        }
        unsigned next = (*p >> 8) & 255;
        if (!next)
            break;
        offset += next;
    }
    return true;
}

static bool xhci_start(const pci_device_t *pci)
{
    volatile uint32_t *cap = pci_mmio(pci, 0, 65536);
    if (!cap || !ownership(cap) || !pci_enable_bus_master(pci))
        return false;
    volatile uint32_t *op = cap + (cap[0] & 255) / 4;
    unsigned scratch = ((cap[2] >> 27) & 31) | ((cap[2] >> 16) & 0x3e0);
    unsigned db = cap[5] & ~3u, rt = cap[6] & ~31u;
    if (db > 0xff00 || rt > 0xffc0 || scratch > 32 || !(op[2] & 1))
        return false;
    op[0] = 0;
    if (!wait_mask(op + 1, 1, 1))
        return false;
    op[0] = 2;
    timer_sleep(2);
    if (!wait_mask(op, 2, 0) || !wait_mask(op + 1, 1 << 11, 0))
        return false;
    xhci_t *h = kcalloc(1, sizeof(*h));
    if (!h || !dma_alloc(&h->memory, 8192) ||
        (scratch && !dma_alloc(&h->scratch, scratch * PAGE_SIZE))) {
        if (h)
            dma_free(&h->memory);
        kfree(h);
        return false;
    }
    dma_zero(&h->memory);
    uintptr_t base = h->memory.phys;
    h->op = op;
    h->doorbell = cap + db / 4;
    h->intr = cap + rt / 4 + 8;
    h->stride = cap[4] & 4 ? 16 : 8;
    h->count = MIN(cap[1] & 255, MAX_SLOTS);
    h->dcbaa = h->memory.virt;
    if (scratch) {
        uint64_t *pages = (void *)(base + 512);
        h->dcbaa[0] = (uintptr_t)pages;
        for (unsigned i = 0; i < scratch; i++)
            pages[i] = h->scratch.phys + i * PAGE_SIZE;
    }
    h->commands = (ring_t){(void *)(base + 1024), 0, 1};
    h->events = (ring_t){(void *)(base + 2048), 0, 1};
    h->input = (void *)(base + 4096);
    trb_t *erst = (void *)(base + 3072);
    *erst = (trb_t){(uintptr_t)h->events.base, 0, TRBS, 0};
    op[14] = h->count;
    write_address(op + 12, base);
    write_address(op + 6, (uintptr_t)h->commands.base | 1);
    h->intr[2] = 1;
    write_address(h->intr + 6, (uintptr_t)h->events.base);
    write_address(h->intr + 4, (uintptr_t)erst);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    op[0] = 1;
    if (!wait_mask(op + 1, 1, 0))
        return false;
    h->ports = cap[1] >> 24;
    scan_ports(h);
    if (!h->failed) {
        usb_watch(h, scan_ports);
        usb_watch_framed();
    }
    return !h->failed;
}

USB_HOST(xhci, 0x30, INIT_HOST);
