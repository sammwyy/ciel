#include "host.h"
#include <arch/platform.h>
#include <ciel/device/input.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/device/usb.h>

static usb_device_t *devices;
static struct {
    usb_msc_transport_t transport;
    block_device_t disk;
} media[4];
static struct {
    void *host;
    void (*scan)(void *);
} hosts[12];
static unsigned host_count;
static bool scanning;

bool usb_host_present(void)
{
    return host_count != 0;
}

void usb_watch(void *host, void (*scan)(void *))
{
    if (host_count < ARRAY_SIZE(hosts)) {
        hosts[host_count].host = host;
        hosts[host_count++].scan = scan;
    }
}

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
    /* BOT 5.3.4: the class reset alone preserves both halt and toggle. */
    if (!d->ops->connected(d) ||
        !d->ops->control(d, (usb_setup_t){0x21, 0xff, 0, d->interface, 0}, NULL) ||
        !d->ops->control(d, (usb_setup_t){2, 1, 0, 128 | d->in.number, 0}, NULL) ||
        !d->ops->control(d, (usb_setup_t){2, 1, 0, d->out.number, 0}, NULL))
        return false;
    d->in.toggle = d->out.toggle = 0;
    return true;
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
        if (p[1] == 4) {
            if (p[0] < 9)
                return false;
            selected = false;
            if (d->in.number && (d->hid || d->out.number))
                continue;
            d->hid = 0;
            d->in = d->out = (usb_endpoint_t){0};
            if (p[3])
                continue;
            if (p[5] == 3 && p[6] == 1 && (p[7] == 1 || p[7] == 2))
                d->hid = p[7];
            else if (p[5] == 3 && !p[6] && !p[7]) {
                /* Only QEMU's non-boot HID tablet has this known report layout. */
                uint8_t desc[18] = {0};
                if (!d->ops->control(d, (usb_setup_t){0x80, 6, 0x100, 0, 18}, desc) ||
                    desc[8] != 0x27 || desc[9] != 0x06 || desc[10] != 1 || desc[11])
                    continue;
                d->hid = 3;
            } else if (p[5] != 8 || p[6] != 6 || p[7] != 0x50)
                continue;
            selected = true;
            d->interface = p[2];
        } else if (selected && p[1] == 5) {
            if (p[0] < 7 || (p[2] & 0x70))
                return false;
            bool in = p[2] & 128;
            if (d->hid ? (!in || (p[3] & 3) != 3) : (p[3] & 3) != 2)
                continue;
            unsigned n = p[4] | (p[5] << 8);
            if (!(p[2] & 15) || !n || n > (d->hid ? 64 : 1024) ||
                (d->hid && (!p[6] || n < (d->hid == 1 ? 8 : d->hid == 3 ? 6 : 3))))
                return false;
            usb_endpoint_t *ep = in ? &d->in : &d->out;
            if (ep->number)
                return false;
            *ep = (usb_endpoint_t){p[2] & 15, 0, p[6], n};
        }
    }
    return d->in.number && (d->hid || d->out.number);
}

bool usb_enumerate(usb_device_t *d, unsigned address)
{
    uint8_t data[512] = {0};
    const usb_ops_t *ops = d->ops;
    if (!ops->control(d, (usb_setup_t){0x80, 6, 0x100, 0, 8}, data) ||
        data[0] != 18 || data[1] != 1)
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
        !ops->control(d, setup, data) || data[0] != 9 || data[1] != 2 ||
        (data[2] | data[3] << 8) != setup.length || !data[5] || !endpoints(d, data, setup.length))
        return false;
    if ((ops->configure && !ops->configure(d)) ||
        !ops->control(d, (usb_setup_t){0, 9, data[5], 0, 0}, NULL)) {
        klog("[usb ] configuration failed\n");
        return false;
    }
    if (d->hid == 3) {
        klog("[%s] absolute tablet ready\n", ops->name);
    } else if (d->hid) {
        if (!ops->control(d, (usb_setup_t){0x21, 11, 0, d->interface, 0}, NULL))
            return false;
        klog("[%s] boot %s ready\n", ops->name, d->hid == 1 ? "keyboard" : "mouse");
    } else {
        unsigned index = 0;
        while (index < ARRAY_SIZE(media) && (media[index].transport.context || media[index].disk.refs))
            index++;
        if (index == ARRAY_SIZE(media))
            return false;
        char name[12];
        ksnprintf(name, sizeof(name), "usb%u", index);
        usb_msc_transport_t *transport = &media[index].transport;
        block_device_t *disk = &media[index].disk;
        *transport = (usb_msc_transport_t){
            .context = d, .bulk_in = bulk_in, .bulk_out = bulk_out,
            .reset = reset, .block_size = BLOCK_SECTOR_SIZE
        };
        if (!usb_msc_probe(disk, transport, name) || !block_device_register(disk)) {
            transport->context = NULL;
            klog("[%s] mass storage probe failed\n", ops->name);
            return false;
        }
        d->disk = disk;
        disk->media_pending = scanning;
        klog("[%s] USB mass storage ready\n", ops->name);
    }
    d->next = devices;
    devices = d;
    return true;
}

static bool has_key(const uint8_t *report, uint8_t usage)
{
    for (int i = 2; i < 8; i++)
        if (report[i] == usage)
            return true;
    return false;
}

static void report(usb_device_t *d, const uint8_t *data, int n)
{
    if (d->hid == 3 && n == 6) {
        mouse_tablet_report(data[1] | data[2] << 8, data[3] | data[4] << 8,
                            (int8_t)data[5], data[0]);
    } else if (d->hid == 2 && n >= 3) {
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
        keyboard_hid_key(0, data[0], false);
        for (int i = 2; i < 8; i++)
            if (d->keys[i] && !has_key(data, d->keys[i]))
                keyboard_hid_key(d->keys[i], data[0], true);
        for (int i = 2; i < 8; i++)
            if (data[i] && !has_key(d->keys, data[i]))
                keyboard_hid_key(data[i], data[0], false);
        memcpy(d->keys, data, 8);
    }
}

bool usb_needs_poll(void)
{
    for (usb_device_t *d = devices; d; d = d->next)
        if (!d->offline && d->hid && !d->irq_input)
            return true;
    return false;
}

void usb_poll(void)
{
    static uint64_t due;
    bool busy = false;
    for (usb_device_t **link = &devices; *link;) {
        usb_device_t *d = *link;
        if (d->disk && d->disk->busy) {
            busy = true;
            link = &d->next;
            continue;
        }
        uint8_t data[64] = {0};
        if (d->ops->connected(d)) {
            if (!d->hid) {
                link = &d->next;
                continue;
            }
            int n = d->ops->poll(d, data);
            if (n >= 0) {
                if (n)
                    report(d, data, n);
                link = &d->next;
                continue;
            }
        }
        *link = d->next;
        d->offline = true;
        if (d->disk) {
            block_remove(d->disk);
            ((usb_msc_transport_t *)d->disk->private_data)->context = NULL;
            d->disk = NULL;
        } else if (d->hid == 3)
            mouse_hid_report(0, 0, 0, 0);
        else
            report(d, data, 8);
        klog("[%s] %s device removed\n", d->ops->name, d->hid ? "HID" : "storage");
    }
    if (!busy && !scanning && host_count && timer_ticks() >= due) {
        scanning = true;
        for (unsigned i = 0; i < host_count; i++)
            hosts[i].scan(hosts[i].host);
        scanning = false;
        due = timer_ticks() + 250;
    }
}
