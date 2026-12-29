/* High-speed root ports. Asynchronous QH for control/BOT; a periodic
 * schedule keeps HID NAKs out of the synchronous transfer path. */
#include "host.h"
#include <arch/platform.h>
#include <ciel/mm/dma.h>
#include <ciel/mm/heap.h>
#include <ciel/lib/string.h>

enum { RUN = 1, RESET = 2, PERIODIC = 16, ASYNC = 32, HALTED = 4096,
       PERIODIC_ON = 1 << 14, ASYNC_ON = 1 << 15, ACTIVE = 128, IN = 256, SETUP = 512 };

typedef struct {
    uint32_t next, alternate;
    volatile uint32_t token;
    uint32_t page[5], high[5], pad[3];
} qtd_t;

typedef struct {
    uint32_t link, endpoint, caps, current;
    qtd_t overlay;
    uint32_t pad[12];
} qh_t;

typedef struct {
    qh_t qh;
    qtd_t td;
    uint8_t report[64];
} periodic_t;

_Static_assert(sizeof(periodic_t) == 256, "one page for the 15 EHCI root ports");

typedef struct {
    volatile uint32_t *regs;
    dma_buffer_t mem;
    unsigned count, seen;
    usb_device_t ports[];
} ehci_t;

static bool wait_bits(volatile uint32_t *reg, unsigned mask, unsigned expected)
{
    for (unsigned i = 0; i < 500000; i++)
        if ((*reg & mask) == expected)
            return true;
    return false;
}

static bool connected(usb_device_t *d)
{
    ehci_t *h = d->host;
    return (h->regs[17 + d->port] & 7) == 5;
}

static void prepare(qtd_t *q, unsigned pid, unsigned n, unsigned toggle, uintptr_t buf)
{
    q->next = q->alternate = 1;
    q->page[0] = buf;
    q->token = (toggle << 31) | (n << 16) | (3 << 10) | pid | ACTIVE;
}

static uint32_t endpoint(usb_device_t *d, usb_endpoint_t *ep)
{
    return d->address | ((ep ? ep->number : 0u) << 8) | (2 << 12) | (1 << 14) |
           ((ep ? ep->packet : d->ep0) << 16);
}

static bool transfer(usb_device_t *d, usb_setup_t *setup, void *data, unsigned n, bool in)
{
    ehci_t *h = d->host;
    volatile uint32_t *op = h->regs;
    usb_endpoint_t *ep = setup ? NULL : in ? &d->in : &d->out;
    qh_t *qh = (void *)(h->mem.phys + 4096);
    qtd_t *q = (void *)(qh + 1);
    uintptr_t buf = h->mem.phys + 8192;
    if (!connected(d) || n > 4096 || !wait_bits(op + 1, ASYNC_ON, 0)) {
        klog("[ehci] not ready %x %x\n", op[0], op[1]);
        return false;
    }
    memset(qh, 0, 512);
    qh->link = (uintptr_t)qh | 2;
    qh->endpoint = endpoint(d, ep) | (1 << 15);
    qh->caps = 1u << 30;
    qh->overlay.next = (uintptr_t)q;
    qh->overlay.alternate = 1;
    if (!in && n)
        memcpy((void *)buf, data, n);
    if (setup) {
        memcpy(q + 3, setup, 8);
        prepare(q, SETUP, 8, 0, (uintptr_t)(q + 3));
        q->next = (uintptr_t)(q + 1);
        q++;
    }
    if (n) {
        prepare(q, in ? IN : 0, n, setup ? 1 : ep->toggle, buf);
        if (setup) {
            q->next = q->alternate = (uintptr_t)(q + 1);
            q++;
        }
    }
    if (setup)
        prepare(q, in ? 0 : IN, 0, 1, 0);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    op[6] = (uintptr_t)qh;
    op[0] |= ASYNC;
    for (unsigned i = 0; i < 2000000 && (q->token & ACTIVE); i++)
        if (qh->overlay.token & 0x40)
            break;
    op[0] &= ~ASYNC;
    if (!wait_bits(op + 1, ASYNC_ON, 0) || (q->token & 0x7fff00f8)) {
        klog("[ehci] transfer %u: token=%x overlay=%x\n",
             setup ? setup->request : 0, q->token, qh->overlay.token);
        return false;
    }
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (setup && n && (q[-1].token & 0x7fff00f8))
        return false;
    if (in && n)
        memcpy(data, (void *)buf, n);
    if (ep)
        ep->toggle ^= ((n + ep->packet - 1) / ep->packet) & 1;
    return true;
}

static bool control(usb_device_t *d, usb_setup_t s, void *data)
{
    return transfer(d, &s, data, s.length, s.type & 128);
}

static bool bulk(usb_device_t *d, void *data, size_t len, bool in)
{
    for (size_t i = 0; i < len; i += 4096)
        if (!transfer(d, NULL, (uint8_t *)data + i, MIN(4096u, len - i), in))
            return false;
    return true;
}

static periodic_t *periodic(usb_device_t *d)
{
    ehci_t *h = d->host;
    return (periodic_t *)(h->mem.phys + 12288) + d->port;
}

static bool configure(usb_device_t *d)
{
    if (!d->hid)
        return d->in.packet == 512 && d->out.packet == 512;
    ehci_t *h = d->host;
    periodic_t *p = periodic(d);
    h->regs[0] &= ~PERIODIC;
    if (!wait_bits(h->regs + 1, PERIODIC_ON, 0))
        return false;
    /* Fixed chain, one QH per root port. Reuse never links a QH twice. */
    uint32_t link = p->qh.link;
    memset(p, 0, sizeof(*p));
    p->qh.link = link;
    p->qh.endpoint = endpoint(d, &d->in);
    p->qh.caps = (1u << 30) | 1;
    p->qh.overlay.next = p->qh.overlay.alternate = 1;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    h->regs[0] |= PERIODIC;
    return true;
}

static int poll(usb_device_t *d, uint8_t *data)
{
    periodic_t *p = periodic(d);
    unsigned token = p->td.token;
    if (token & ACTIVE)
        return 0;
    if (token & 0x78)
        return -1;
    unsigned n = 0;
    if (p->td.page[0]) {
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        n = d->in.packet - ((token >> 16) & 0x7fff);
        if (n > d->in.packet)
            return -1;
        memcpy(data, p->report, n);
        d->in.toggle ^= 1;
    }
    prepare(&p->td, IN, d->in.packet, d->in.toggle, (uintptr_t)p->report);
    __atomic_thread_fence(__ATOMIC_RELEASE);
    p->qh.overlay.next = (uintptr_t)&p->td;
    ehci_t *h = d->host;
    if (!(h->regs[0] & PERIODIC))
        h->regs[0] |= PERIODIC;
    return n;
}

static bool ownership(const pci_device_t *p, unsigned offset)
{
    for (int i = 0; i < 48 && offset >= 64 && offset <= 248; i++) {
        uint32_t cap = pci_config_read32(p->bus, p->slot, p->func, offset);
        if ((cap & 255) == 1) {
            pci_config_write32(p->bus, p->slot, p->func, offset, cap | (1u << 24));
            for (int j = 0; j < 100; j++) {
                if (!(pci_config_read32(p->bus, p->slot, p->func, offset) & (1 << 16))) {
                    pci_config_write32(p->bus, p->slot, p->func, offset + 4, 0);
                    return true;
                }
                timer_sleep(10);
            }
            return false;
        }
        offset = (cap >> 8) & 255;
    }
    return true;
}

static void scan_ports(void *context);

static bool ehci_start(const pci_device_t *pci)
{
    volatile uint32_t *cap = pci_mmio(pci, 0, 4096);
    if (!cap || !ownership(pci, (cap[2] >> 8) & 255) || !pci_enable_bus_master(pci))
        return false;
    volatile uint32_t *op = cap + (cap[0] & 255) / 4;
    unsigned ports = cap[1] & 15;
    op[0] = 0;
    if (!wait_bits(op + 1, HALTED, HALTED))
        return false;
    op[0] = RESET;
    if (!wait_bits(op, RESET, 0))
        return false;
    ehci_t *h = kcalloc(1, sizeof(*h) + ports * sizeof(usb_device_t));
    if (!h || !dma_alloc(&h->mem, 16384)) {
        kfree(h);
        return false;
    }
    h->regs = op;
    dma_zero(&h->mem);
    uint32_t head = 1;
    for (unsigned i = 0; i < ports; i++) {
        periodic_t *p = (periodic_t *)(h->mem.phys + 12288) + i;
        p->qh.link = head;
        p->qh.overlay.next = p->qh.overlay.alternate = 1;
        head = (uintptr_t)p | 2;
    }
    for (unsigned i = 0; i < 1024; i++)
        ((uint32_t *)h->mem.virt)[i] = head;
    op[2] = op[4] = 0;
    op[5] = h->mem.phys;
    op[0] = RUN | (8 << 16);
    op[16] = 1;
    for (unsigned i = 0; i < ports; i++)
        op[17 + i] |= 1 << 12;
    timer_sleep(25);
    h->count = ports;
    scan_ports(h);
    usb_watch(h, scan_ports);
    return true;
}

static void scan_ports(void *context)
{
    static const usb_ops_t ops = {"ehci", connected, control, configure, bulk, poll, NULL, NULL};
    ehci_t *h = context;
    for (unsigned i = 0; i < h->count; i++) {
        volatile uint32_t *port = h->regs + 17 + i;
        usb_device_t *d = &h->ports[i];
        if (d->offline && d->hid) {
            h->regs[0] &= ~PERIODIC;
            if (!wait_bits(h->regs + 1, PERIODIC_ON, 0))
                continue;
            periodic(d)->qh.caps = 0;
            d->hid = 0;
            h->regs[0] |= PERIODIC;
        }
        if (!(*port & 1)) {
            h->seen &= ~(1u << i);
            continue;
        }
        if ((*port & (1 << 13)) || ((h->seen & (1u << i)) && !(*port & 2)) ||
            (d->ops && !d->offline))
            continue;
        h->seen |= 1u << i;
        *port = (*port & ~4u) | (1 << 8);
        timer_sleep(55);
        *port &= ~(1u << 8);
        timer_sleep(15);
        if (!(*port & 4)) {
            *port |= 1 << 13; /* port owner: companion */
            continue;
        }
        *d = (usb_device_t){.ops = &ops, .host = h, .port = i, .ep0 = 64, .speed = 3};
        if (!usb_enumerate(d, i + 1)) {
            d->offline = true;
            klog("[ehci] port %u enumeration failed: address=%u HID=%u in=%u\n",
                 i, d->address, d->hid, d->in.packet);
            *port &= ~4u;
        }
    }
}

USB_HOST(ehci, 0x20, INIT_HOST);
