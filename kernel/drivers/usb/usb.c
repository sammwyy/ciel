#include "host.h"
#include <ciel/arch.h>
#include <ciel/driver.h>
#include <ciel/input.h>
#include <ciel/storage.h>
#include <ciel/string.h>
#include <ciel/usb.h>

static usb_device_t *devices, *storage;
static usb_msc_transport_t transport;
static block_device_t disk;

static bool bulk_in(void *ctx, void *data, size_t n)
{
    usb_device_t *d = ctx;
    return d->ops->connected(d) && d->ops->bulk(d, data, n, true);
}

static bool bulk_out(void *ctx, void *data, size_t n)
{
    usb_device_t *d = ctx;
    return d->ops->connected(d) && d->ops->bulk(d, data, n, false);
}

static bool reset(void *ctx)
{
    usb_device_t *d = ctx;
    d->in.toggle = d->out.toggle = 0;
    return d->ops->connected(d) &&
           d->ops->control(d, (usb_setup_t){0x21, 0xff, 0, d->interface, 0}, NULL);
}

static bool endpoints(usb_device_t *d, uint8_t *config, unsigned total)
{
    bool selected = false;
    for (unsigned i = 0; i < total; i += config[i]) {
        uint8_t *p = config + i;
        if (p[0] < 2 || p[0] > total - i) {
            klog("[usb ] malformed descriptor %u/%u length=%u\n", i, total, p[0]);
            return false;
        }
        if (p[1] == 4 && p[0] >= 9) {
            if (selected)
                break;
            if (p[3])
                continue;
            if (p[5] == 3 && p[6] == 1 && (p[7] == 1 || p[7] == 2))
                d->hid = p[7];
            else if (storage || p[5] != 8 || p[6] != 6 || p[7] != 0x50)
                continue;
            selected = true;
            d->interface = p[2];
        } else if (selected && p[1] == 5 && p[0] >= 7) {
            bool in = p[2] & 128;
            if (d->hid ? (!in || (p[3] & 3) != 3) : (p[3] & 3) != 2)
                continue;
            unsigned n = p[4] | (p[5] << 8);
            if (!(p[2] & 15) || !n || n > (d->hid ? 64 : 1024) ||
                (d->hid && (!p[6] || n < (d->hid == 1 ? 8 : 3))))
                return false;
            usb_endpoint_t *ep = in ? &d->in : &d->out;
            *ep = (usb_endpoint_t){p[2] & 15, 0, p[6], n};
        }
    }
    return d->in.number && (d->hid || d->out.number);
}

bool usb_enumerate(usb_device_t *d, unsigned address)
{
    uint8_t data[512] = {0};
    const usb_ops_t *ops = d->ops;
    if (!ops->control(d, (usb_setup_t){0x80, 6, 0x100, 0, 8}, data))
        return false;
    unsigned packet = d->speed == 4 && data[7] == 9 ? 512 : data[7];
    if (packet != 8 && packet != 16 && packet != 32 && packet != 64 && packet != 512)
        return false;
    d->ep0 = packet;
    if (address) { /* xHCI sets the address in its Address Device command. */
        if (!ops->control(d, (usb_setup_t){0, 5, address, 0, 0}, NULL))
            return false;
        d->address = address;
        timer_sleep(2);
    }
    usb_setup_t setup = {0x80, 6, 0x200, 0, 9};
    if (!ops->control(d, setup, data) || data[1] != 2)
        return false;
    setup.length = data[2] | (data[3] << 8);
    if (setup.length < 9 || setup.length > sizeof(data) ||
        !ops->control(d, setup, data) || !data[5] || !endpoints(d, data, setup.length))
        return false;
    if ((ops->configure && !ops->configure(d)) ||
        !ops->control(d, (usb_setup_t){0, 9, data[5], 0, 0}, NULL)) {
        klog("[usb ] configuration failed\n");
        return false;
    }
    if (d->hid) {
        if (!ops->control(d, (usb_setup_t){0x21, 11, 0, d->interface, 0}, NULL))
            return false;
        klog("[%s] boot %s ready\n", ops->name, d->hid == 1 ? "keyboard" : "mouse");
    } else {
        transport = (usb_msc_transport_t){
            .context = d, .bulk_in = bulk_in, .bulk_out = bulk_out,
            .reset = reset, .block_size = BLOCK_SECTOR_SIZE
        };
        if (!reset(d) || !usb_msc_probe(&disk, &transport, "usb0")) {
            klog("[%s] mass storage probe failed\n", ops->name);
            return false;
        }
        storage = d;
        klog("[%s] USB mass storage ready\n", ops->name);
        storage_mount_device(&disk);
    }
    d->next = devices;
    devices = d;
    return true;
}

static void report(usb_device_t *d, const uint8_t *data, int n)
{
    if (d->hid == 2 && n >= 3) {
        mouse_hid_report((int8_t)data[1], (int8_t)data[2], n > 3 ? (int8_t)data[3] : 0,
                         data[0]);
        if (!d->keys[0] && (data[1] || data[2])) {
            d->keys[0] = 1;
            klog("[%s] relative pointer active\n", d->ops->name);
        }
    } else if (d->hid == 1 && n >= 8) {
        for (int i = 2; i < 8; i++)
            if (data[i] && data[i] < 4)
                return; /* rollover */
        keyboard_hid_key(0, data[0]);
        for (int i = 2; i < 8; i++) {
            int j = 2;
            while (j < 8 && d->keys[j] != data[i])
                j++;
            if (data[i] && j == 8)
                keyboard_hid_key(data[i], data[0]);
        }
        memcpy(d->keys, data, 8);
    }
}

void usb_poll(void)
{
    for (usb_device_t *d = devices; d; d = d->next) {
        if (d->offline || (d == storage && disk.busy))
            continue;
        uint8_t data[64] = {0};
        if (d->ops->connected(d)) {
            if (!d->hid)
                continue;
            int n = d->ops->poll(d, data);
            if (n >= 0) {
                if (n)
                    report(d, data, n);
                continue;
            }
        }
        d->offline = true;
        if (d == storage)
            block_remove(&disk);
        else
            report(d, data, 8);
        klog("[%s] %s device removed\n", d->ops->name, d->hid ? "HID" : "storage");
    }
}

void usb_init(void)
{
    /* Route full/low-speed ports to companions before scanning UHCI. */
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0; i < device_count(); i++) {
            kernel_device_t *dev = device_at(i);
            const pci_device_t *p = dev->bus_data;
            if (dev->bus != DEVICE_BUS_PCI || p->class_code != 12 || p->subclass != 3)
                continue;
            if (!pass && p->prog_if == 0x20)
                ehci_start(p);
            if (!pass && p->prog_if == 0x30)
                xhci_start(p);
            if (pass && p->prog_if == 0)
                uhci_start(p);
        }
    }
}
