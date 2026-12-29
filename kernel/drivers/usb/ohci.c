/* OpenHCI 1.0a, sections 4-7. One synchronous list at a time on the BSP;
 * interrupt IN endpoints stay scheduled while a disk transfer is pending. */
#include "host.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/lib/string.h>
#include <ciel/mm/dma.h>
#include <ciel/mm/heap.h>

enum {
    CONTROL = 1, COMMAND, STATUS, ENABLE, DISABLE, HCCA, PERIOD_CURRENT,
    CONTROL_HEAD, CONTROL_CURRENT, BULK_HEAD, BULK_CURRENT, DONE,
    INTERVAL, REMAINING, FRAME, PERIOD_START, LS_THRESHOLD, RH_A, RH_B, RH_STATUS, PORT,
    WDH = 2, UNRECOVERABLE = 16, OWNED = 1 << 8, OPERATIONAL = 2 << 6,
    PERIODIC = 4, CLE = 16, BLE = 32, SKIP = 1 << 14,
    CONNECT = 1, ENABLED = 2, RESET = 16, LOW_SPEED = 512, CHANGE = 1 << 16,
    OUT = 1 << 19, IN = 2 << 19, ROUND = 1 << 18, DATA0 = 2u << 24, DATA1 = 3u << 24,
    MAX_PORTS = 15, SLOTS = MAX_PORTS + USB_HUB_PORTS
};

typedef struct {
    volatile uint32_t flags, tail, head, next;
} ed_t;

typedef struct {
    volatile uint32_t flags, buffer, next, end;
} td_t;

typedef struct {
    uint32_t table[32], frame;
    volatile uint32_t done;
    uint8_t reserved[120];
    ed_t control, bulk, periodic[SLOTS];
    td_t sync[4], input[SLOTS][2];
    usb_setup_t setup;
    uint8_t reports[SLOTS][64];
} schedule_t;

_Static_assert(sizeof(schedule_t) <= PAGE_SIZE, "OHCI schedule");

typedef struct {
    volatile uint32_t *regs;
    dma_buffer_t memory;
    schedule_t *schedule;
    unsigned ports, seen, armed, complete;
    bool failed;
    usb_hub_t *hub;
    usb_device_t devices[];
} ohci_t;

static bool connected(usb_device_t *d)
{
    ohci_t *h = d->host;
    return !d->lost && !h->failed && (h->regs[PORT + d->port] & (CONNECT | ENABLED | CHANGE)) ==
                         (CONNECT | ENABLED);
}

static unsigned endpoint(usb_device_t *d, unsigned number, unsigned packet)
{
    return d->address | number << 7 | (d->speed == 2 ? 1 << 13 : 0) | packet << 16;
}

static void prepare(td_t *td, unsigned flags, void *buffer, unsigned length)
{
    td->flags = 0xf0000000u | flags;
    td->buffer = (uintptr_t)buffer;
    td->end = length ? (uintptr_t)buffer + length - 1 : 0;
    td->next = (uintptr_t)(td + 1);
}

/* A condition code alone is not ownership: the HC still uses NextTD for
 * its reverse done list until it writes the list back to the HCCA. */
static bool collect(ohci_t *h, td_t *last)
{
    schedule_t *s = h->schedule;
    if (h->regs[STATUS] & UNRECOVERABLE)
        h->failed = true;
    if (!(h->regs[STATUS] & WDH))
        return false;
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    uintptr_t addr = s->done & ~15u;
    bool done = false;
    for (unsigned n = 0; addr && n < SLOTS + 3; n++) {
        if (addr < (uintptr_t)s->sync || addr >= (uintptr_t)&s->setup) {
            h->failed = true;
            break;
        }
        td_t *td = (void *)addr;
        if (td == last || (addr < (uintptr_t)s->input && (td->flags >> 28)))
            done = true;
        if (addr >= (uintptr_t)s->input)
            h->complete |= 1u << ((addr - (uintptr_t)s->input) / sizeof(s->input[0]));
        addr = td->next & ~15u;
    }
    s->done = 0;
    h->regs[STATUS] = WDH;
    return done;
}

static bool submit(usb_device_t *d, usb_endpoint_t *ep, unsigned count)
{
    ohci_t *h = d->host;
    schedule_t *s = h->schedule;
    ed_t *ed = ep ? &s->bulk : &s->control;
    if (!connected(d))
        return false;
    ed->tail = (uintptr_t)&s->sync[count];
    ed->head = (uintptr_t)s->sync;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    ed->flags = ep ? endpoint(d, ep->number, ep->packet) : endpoint(d, 0, d->ep0);
    h->regs[COMMAND] = ep ? 4 : 2;
    uint64_t deadline = timer_ticks() + 2000;
    for (unsigned spin = 0; spin < 5000000 && !h->failed; spin++) {
        bool done = collect(h, &s->sync[count - 1]);
        if (done) {
            ed->flags = SKIP;
            for (unsigned i = 0; i < count; i++)
                if ((s->sync[i].flags >> 28) || s->sync[i].buffer)
                    return false;
            return true;
        }
        if (!connected(d) || timer_ticks() >= deadline)
            break;
        io_wait();
    }
    /* Stop fetching this ED before reusing the synchronous chain. The
     * periodic list must keep running when a disk disappears mid-read. */
    ed->flags = SKIP;
    unsigned mask = ep ? BLE : CLE;
    h->regs[CONTROL] &= ~mask;
    unsigned frame = h->regs[FRAME] & 0xffff;
    for (unsigned i = 0; i < 100000; i++) {
        collect(h, NULL);
        if ((uint16_t)(h->regs[FRAME] - frame) >= 2 && !h->failed) {
            h->regs[ep ? BULK_CURRENT : CONTROL_CURRENT] = 0;
            collect(h, NULL);
            h->regs[CONTROL] |= mask;
            return false;
        }
        io_wait();
    }
    h->regs[CONTROL] = 0;
    h->failed = true;
    return false;
}

static bool control(usb_device_t *d, usb_setup_t setup, void *data)
{
    ohci_t *h = d->host;
    schedule_t *s = h->schedule;
    void *bounce = (void *)(h->memory.phys + PAGE_SIZE);
    unsigned n = setup.length, count = 1;
    bool in = setup.type & 128;
    if (n > PAGE_SIZE || h->failed)
        return false;
    s->setup = setup;
    prepare(s->sync, DATA0, &s->setup, 8);
    if (n) {
        if (!in)
            memcpy(bounce, data, n);
        prepare(&s->sync[count++], DATA1 | (in ? IN : OUT), bounce, n);
    }
    prepare(&s->sync[count++], DATA1 | (in ? OUT : IN), NULL, 0);
    if (!submit(d, NULL, count))
        return false;
    if (n && in)
        memcpy(data, bounce, n);
    return true;
}

static bool bulk(usb_device_t *d, void *data, size_t length, bool in)
{
    ohci_t *h = d->host;
    usb_endpoint_t *ep = in ? &d->in : &d->out;
    void *bounce = (void *)(h->memory.phys + PAGE_SIZE);
    for (unsigned i = 0; i < length; i += PAGE_SIZE) {
        unsigned n = MIN(length - i, PAGE_SIZE);
        if (!in)
            memcpy(bounce, (uint8_t *)data + i, n);
        prepare(h->schedule->sync, (ep->toggle ? DATA1 : DATA0) | (in ? IN : OUT), bounce, n);
        if (!submit(d, ep, 1))
            return false;
        ep->toggle ^= ((n + ep->packet - 1) / ep->packet) & 1;
        if (in)
            memcpy((uint8_t *)data + i, bounce, n);
    }
    return true;
}

static bool configure(usb_device_t *d)
{
    if (d->hid)
        return d->in.packet <= (d->speed == 2 ? 8 : 64);
    return d->speed == 1 && d->in.packet <= 64 && d->out.packet <= 64;
}

static int poll(usb_device_t *d, uint8_t *data)
{
    ohci_t *h = d->host;
    schedule_t *s = h->schedule;
    unsigned i = d->address - 1, bit = 1u << i, n = 0;
    td_t *td = s->input[i];
    ed_t *ed = &s->periodic[i];
    collect(h, NULL);
    if (h->failed)
        return -1;
    if (h->armed & bit) {
        if (!(h->complete & bit))
            return 0;
        h->complete &= ~bit;
        if (td->flags >> 28)
            return -1;
        n = td->buffer ? td->buffer - (uintptr_t)s->reports[i] : d->in.packet;
        if (n > d->in.packet)
            return -1;
        memcpy(data, s->reports[i], n);
        d->in.toggle ^= 1;
    }
    h->armed |= bit;
    ed->flags = SKIP;
    prepare(td, IN | ROUND | (d->in.toggle ? DATA1 : DATA0), s->reports[i], d->in.packet);
    ed->tail = (uintptr_t)(td + 1);
    ed->head = (uintptr_t)td;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    ed->flags = endpoint(d, d->in.number, d->in.packet);
    return n;
}

static void retire(usb_device_t *d)
{
    ohci_t *h = d->host;
    unsigned i = d->address - 1, bit = 1u << i;
    if (!(h->armed & bit))
        return;
    h->schedule->periodic[i].flags = SKIP;
    timer_sleep(3);
    collect(h, NULL);
    h->armed &= ~bit;
    h->complete &= ~bit;
}

static void scan_ports(void *context)
{
    static const usb_ops_t ops = {"ohci", connected, control, configure, bulk, poll, NULL, NULL};
    ohci_t *h = context;
    for (unsigned i = 0; !h->failed && i < h->ports; i++) {
        volatile uint32_t *port = h->regs + PORT + i;
        usb_device_t *d = &h->devices[i];
        unsigned bit = 1u << i;
        if (d->ops && !d->offline)
            continue;
        if (d->address)
            retire(d);
        if (!(*port & CONNECT)) {
            h->seen &= ~bit;
            continue;
        }
        if ((h->seen & bit) && !(*port & CHANGE))
            continue;
        h->seen |= bit;
        *port = CHANGE;
        timer_sleep(100);
        *port = RESET;
        for (unsigned j = 0; j < 100 && (*port & RESET); j++)
            timer_sleep(1);
        timer_sleep(10);
        *d = (usb_device_t){.ops = &ops, .host = h, .port = i, .ep0 = 8,
                            .speed = *port & LOW_SPEED ? 2 : 1};
        if ((*port & RESET) || !connected(d) || !usb_enumerate_root(d, &h->hub)) {
            d->offline = true;
            *port = 1; /* clear port enable */
            klog("[ohci] port %u enumeration failed\n", i);
        }
    }
    usb_hub_scan(&h->hub, h->ports, retire);
}

static bool ohci_start(const pci_device_t *pci)
{
    volatile uint32_t *r = pci_mmio(pci, 0, 256);
    if (!r || (r[0] & 255) != 0x10)
        return false;
    if (r[CONTROL] & OWNED) {
        r[COMMAND] = 8;
        for (unsigned i = 0; i < 100 && (r[CONTROL] & OWNED); i++)
            timer_sleep(5);
        if (r[CONTROL] & OWNED)
            return false;
    }
    unsigned ports = r[RH_A] & 255, interval = r[INTERVAL] & 0x3fff;
    if (!ports || ports > MAX_PORTS || interval < 10000 || !pci_enable_bus_master(pci))
        return false;
    r[DISABLE] = ~0u;
    r[CONTROL] = 0;
    timer_sleep(50);
    r[COMMAND] = 1;
    for (unsigned i = 0; i < 10000 && (r[COMMAND] & 1); i++)
        io_wait();
    if (r[COMMAND] & 1)
        return false;
    ohci_t *h = kcalloc(1, sizeof(*h) + ports * sizeof(usb_device_t));
    if (!h || !dma_alloc(&h->memory, 2 * PAGE_SIZE)) {
        kfree(h);
        return false;
    }
    dma_zero(&h->memory);
    schedule_t *s = h->schedule = h->memory.virt;
    h->regs = r;
    h->ports = ports;
    s->control.flags = s->bulk.flags = SKIP;
    for (unsigned i = 0; i < ports + USB_HUB_PORTS; i++) {
        s->periodic[i].flags = SKIP;
        if (i)
            s->periodic[i].next = (uintptr_t)&s->periodic[i - 1];
    }
    for (unsigned i = 0; i < 32; i++)
        s->table[i] = (uintptr_t)&s->periodic[ports + USB_HUB_PORTS - 1];
    __atomic_thread_fence(__ATOMIC_RELEASE);
    r[HCCA] = h->memory.phys;
    r[CONTROL_HEAD] = (uintptr_t)&s->control;
    r[BULK_HEAD] = (uintptr_t)&s->bulk;
    r[INTERVAL] = interval | ((interval - 210) * 6 / 7 << 16) | (~r[REMAINING] & 0x80000000);
    r[PERIOD_START] = interval * 9 / 10;
    r[STATUS] = ~0u;
    r[CONTROL] = OPERATIONAL | PERIODIC | CLE | BLE;
    r[RH_STATUS] = 1 << 16;
    for (unsigned i = 0; i < ports; i++)
        r[PORT + i] = 1 << 8;
    timer_sleep(2 * (r[RH_A] >> 24) + 10);
    scan_ports(h);
    usb_watch(h, scan_ports);
    return true;
}

USB_HOST(ohci, 0x10, INIT_COMPANION);
