/* One DMA schedule per UHCI controller. */
#include "host.h"
#include <arch/platform.h>
#include <ciel/mm/dma.h>
#include <ciel/mm/heap.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include <ciel/device/pci.h>
#include <ciel/lib/string.h>

#define UHCI_PORT_COUNT  2
#define UHCI_TD_COUNT    64
#define UHCI_BULK_TD_BATCH 8
#define UHCI_TIMEOUT_MS  5000u

#define UHCI_CMD         0x00
#define UHCI_STATUS      0x02
#define UHCI_INTR        0x04
#define UHCI_FRAME       0x06
#define UHCI_FRAME_BASE  0x08
#define UHCI_SOF         0x0C
#define UHCI_PORTSC      0x10

#define UHCI_CMD_RUN     0x0001
#define UHCI_CMD_RESET   0x0002
#define UHCI_CMD_CONFIG  0x0040
#define UHCI_CMD_MAXP    0x0080
#define UHCI_STATUS_HALTED 0x0020

#define UHCI_PORT_CONNECT 0x0001
#define UHCI_PORT_ENABLE  0x0004
#define UHCI_PORT_RESET   0x0200

#define UHCI_LINK_TERM    0x00000001u
#define UHCI_TD_ACTIVE    0x00800000u
#define UHCI_TD_IOC       0x01000000u
#define UHCI_TD_ERROR     0x007E0000u

#define USB_PID_OUT       0xE1
#define USB_PID_IN        0x69
#define USB_PID_SETUP     0x2D

typedef struct PACKED {
    uint32_t link;
    volatile uint32_t status;
    uint32_t token;
    uint32_t buffer;
} uhci_td_t;

typedef struct {
    uint16_t io;
    dma_buffer_t memory;
    usb_device_t devices[UHCI_PORT_COUNT];
    uint32_t periodic;
    unsigned seen;
    irq_listener_t listener;
} uhci_t;

static volatile unsigned uhci_irqs;

static void acknowledge(void *context)
{
    uhci_t *h = context;
    uint16_t status = inw(h->io + UHCI_STATUS);
    if (status & 1) {
        outw(h->io + UHCI_STATUS, 1);
        uhci_irqs++;
    }
}

/* Frame list, synchronous chain, two interrupt TDs and report buffers,
 * then a page for bouncing synchronous transfers. */
static uhci_td_t *chain(uhci_t *h)
{
    return (void *)(h->memory.phys + 4096);
}

static void td(uhci_td_t *t, usb_device_t *d, uint8_t pid, unsigned ep,
               unsigned toggle, unsigned n, uintptr_t buffer, uint32_t next)
{
    t->link = next;
    t->token = pid | d->address << 8 | ep << 15 | toggle << 19 | ((n - 1) & 2047) << 21;
    t->buffer = buffer;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    t->status = UHCI_TD_ACTIVE | (3u << 27) | (d->speed == 2 ? 1 << 26 : 0) |
                (d->irq_input && ep ? UHCI_TD_IOC : 0);
}

static void schedule(uhci_t *h, uint32_t first)
{
    volatile uint32_t *frames = h->memory.virt;
    __atomic_thread_fence(__ATOMIC_RELEASE);
    for (unsigned i = 0; i < 1024; i++)
        frames[i] = first;
}

static bool connected(usb_device_t *d)
{
    uhci_t *h = d->host;
    return (inw(h->io + UHCI_PORTSC + 2 * d->port) & 3) == UHCI_PORT_CONNECT;
}

static bool submit(usb_device_t *d, unsigned count)
{
    uhci_t *h = d->host;
    uhci_td_t *list = chain(h);
    for (unsigned i = 0; i + 1 < count; i++)
        list[i].link = (uintptr_t)&list[i + 1];
    schedule(h, (uintptr_t)list);
    uint64_t deadline = timer_ticks() + UHCI_TIMEOUT_MS;
    unsigned n = 0;
    for (unsigned spin = 0; n < count && spin < 4000000; spin++) {
        uint32_t status = list[n].status;
        if (!(status & UHCI_TD_ACTIVE)) {
            if ((status & (UHCI_TD_ERROR & ~(1u << 19))) ||
                (status & 2047) != (list[n].token >> 21))
                break;
            n++;
        } else if (timer_ticks() >= deadline || !connected(d)) {
            break;
        } else {
            io_wait();
        }
    }
    schedule(h, h->periodic);
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    if (n != count)
        klog("[uhci] TD %u/%u: %08x %08x\n", n, count, list[n].status, list[n].token);
    return n == count;
}

static bool control(usb_device_t *d, usb_setup_t s, void *data)
{
    uhci_t *h = d->host;
    uhci_td_t *t = chain(h);
    uintptr_t base = h->memory.phys + 8192;
    if (s.length > (UHCI_TD_COUNT - 2) * d->ep0)
        return false;
    bool in = s.type & 0x80;
    memcpy((void *)base, &s, 8);
    if (!in && s.length)
        memcpy((void *)(base + 64), data, s.length);
    td(t, d, USB_PID_SETUP, 0, 0, 8, base, UHCI_LINK_TERM);
    unsigned count = 1;
    for (unsigned i = 0; i < s.length; i += d->ep0) {
        td(t + count, d, in ? USB_PID_IN : USB_PID_OUT, 0, count & 1,
           MIN(d->ep0, s.length - i), base + 64 + i, UHCI_LINK_TERM);
        count++;
    }
    td(t + count, d, in ? USB_PID_OUT : USB_PID_IN, 0, 1, 0, 0, UHCI_LINK_TERM);
    if (!submit(d, count + 1))
        return false;
    if (in && s.length)
        memcpy(data, (void *)(base + 64), s.length);
    return true;
}

static bool bulk(usb_device_t *d, void *buffer, size_t n, bool in)
{
    uhci_t *h = d->host;
    usb_endpoint_t *ep = in ? &d->in : &d->out;
    uintptr_t base = h->memory.phys + 8192;
    uint8_t *p = buffer;
    while (n) {
        unsigned size = MIN(n, ep->packet * UHCI_BULK_TD_BATCH);
        if (!in)
            memcpy((void *)base, p, size);
        unsigned count = 0;
        for (unsigned i = 0; i < size; i += ep->packet) {
            td(chain(h) + count++, d, in ? USB_PID_IN : USB_PID_OUT, ep->number,
               ep->toggle, MIN(ep->packet, size - i), base + i, UHCI_LINK_TERM);
            ep->toggle ^= 1;
        }
        if (!submit(d, count))
            return false;
        if (in)
            memcpy(p, (void *)base, size);
        p += size;
        n -= size;
    }
    return true;
}

static bool configure(usb_device_t *d)
{
    return d->in.packet <= 64 && d->out.packet <= 64;
}

static int poll(usb_device_t *d, uint8_t *report)
{
    uhci_t *h = d->host;
    uhci_td_t *t = chain(h) + UHCI_TD_COUNT + d->port;
    uint32_t status = t->status;
    if (status & UHCI_TD_ACTIVE)
        return 0;
    if (status & (UHCI_TD_ERROR & ~(1u << 19)))
        return -1;
    unsigned n = 0;
    if (t->buffer) {
        __atomic_thread_fence(__ATOMIC_ACQUIRE);
        n = (status + 1) & 2047;
        if (n > d->in.packet)
            return -1;
        memcpy(report, (void *)t->buffer, n);
        d->in.toggle ^= 1;
    } else {
        t->link = h->periodic;
        h->periodic = (uintptr_t)t;
    }
    td(t, d, USB_PID_IN, d->in.number, d->in.toggle, d->in.packet,
       h->memory.phys + 6144 + d->port * 64, t->link);
    if (!n)
        schedule(h, h->periodic);
    return n;
}

static void scan_ports(void *context)
{
    static const usb_ops_t ops = {"uhci", connected, control, configure, bulk, poll};
    uhci_t *h = context;
    for (unsigned i = 0; i < UHCI_PORT_COUNT; i++) {
        uint16_t port = h->io + UHCI_PORTSC + 2 * i;
        usb_device_t *d = &h->devices[i];
        uhci_td_t *t = chain(h) + UHCI_TD_COUNT + i;
        if (d->offline && t->buffer) {
            /* Unlink before reusing the port's TD. Wait out any frame
             * that may already have fetched it. */
            schedule(h, UHCI_LINK_TERM);
            timer_sleep(2);
            memset(t, 0, sizeof(*t));
            h->periodic = UHCI_LINK_TERM;
            for (unsigned j = 0; j < UHCI_PORT_COUNT; j++) {
                uhci_td_t *other = chain(h) + UHCI_TD_COUNT + j;
                if (other->buffer) {
                    other->link = h->periodic;
                    h->periodic = (uintptr_t)other;
                }
            }
            schedule(h, h->periodic);
        }
        if (!(inw(port) & UHCI_PORT_CONNECT)) {
            h->seen &= ~(1u << i);
            continue;
        }
        if (((h->seen & (1u << i)) && !(inw(port) & 2)) || (d->ops && !d->offline))
            continue;
        h->seen |= 1u << i;
        outw(port, UHCI_PORT_RESET | 2); /* clear connect-change before addressing */
        timer_sleep(50);
        outw(port, UHCI_PORT_ENABLE);
        timer_sleep(10);
        *d = (usb_device_t){.host = h, .ops = &ops, .port = i, .ep0 = 8,
                            .speed = (inw(port) & 0x100) ? 2 : 1};
        if (!usb_enumerate(d, i + 1)) {
            d->offline = true;
            outw(port, 0);
        }
    }
}

static bool uhci_start(const pci_device_t *pci)
{
    uint32_t io = pci_bar(pci, 4);
    if (!io || io > 0xffe0 || !(pci_config_read32(pci->bus, pci->slot, pci->func, 0x20) & 1) ||
        !pci_enable_io(pci) || !pci_enable_bus_master(pci))
        return false;
    uhci_t *h = kcalloc(1, sizeof(*h));
    if (!h || !dma_alloc(&h->memory, 12288)) {
        kfree(h);
        return false;
    }
    h->io = io;
    dma_zero(&h->memory);
    h->periodic = UHCI_LINK_TERM;
    schedule(h, h->periodic);
    outw(io + UHCI_CMD, UHCI_CMD_RESET);
    timer_sleep(10);
    outw(io + UHCI_INTR, 0);
    outw(io + UHCI_STATUS, 0xffff);
    outl(io + UHCI_FRAME_BASE, h->memory.phys);
    outw(io + UHCI_FRAME, 0);
    outb(io + UHCI_SOF, 64);
    outw(io + UHCI_CMD, UHCI_CMD_RUN | UHCI_CMD_CONFIG | UHCI_CMD_MAXP);
    scan_ports(h);
    usb_watch(h, scan_ports);
    unsigned hid = 0;
    for (unsigned i = 0; i < UHCI_PORT_COUNT; i++)
        if (h->devices[i].hid && !h->devices[i].offline)
            hid |= 1u << i;
    /* Only wake the BSP for completed interrupt IN reports. The loop
     * consumes and rearms them, including after a missed IRQ. */
    h->listener = (irq_listener_t){.ack = acknowledge, .context = h};
    if (hid && pci->irq_pin && !(pci->command & (1u << 10)) &&
        irq_listen(pci->irq_line, &h->listener)) {
        for (unsigned i = 0; i < UHCI_PORT_COUNT; i++)
            h->devices[i].irq_input = (hid & (1u << i)) != 0;
        outw(io + UHCI_INTR, 1u << 2);
        klog("[uhci] HID wakeups on IRQ %u\n", pci->irq_line);
    }
    return true;
}

USB_HOST(uhci, 0x00, INIT_COMPANION);
