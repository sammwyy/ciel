#include "host.h"
#include <arch/platform.h>
#include <ciel/audio/audio.h>
#include <ciel/device/input.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/device/usb.h>
#include <ciel/mm/heap.h>
#include <ciel/net/net.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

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
static bool framed;
static const usb_network_t *network_drivers[3];
static const usb_network_t *network;
static usb_device_t *adapter;
static bool isochronous;
static const usb_audio_t *pcm;
static usb_device_t *speaker;

void usb_watch_framed(void) { framed = true; }
void usb_watch_iso(void) { isochronous = true; }

bool usb_audio_candidate(void)
{
    return isochronous && !audio_available();
}

bool usb_audio_bind(const usb_audio_t *driver)
{
    if (pcm || !usb_audio_candidate() || !driver || !driver->probe ||
        !driver->healthy || !driver->remove)
        return false;
    pcm = driver;
    return true;
}

bool usb_network_candidate(void)
{
    return framed && !ethernet_available() && !wifi_present();
}

bool usb_network_bind(const usb_network_t *driver)
{
    if (!usb_network_candidate() || !driver || !driver->probe || !driver->remove ||
        (driver->device_class != 2 && driver->device_class != 255))
        return false;
    for (unsigned i = 0; i < ARRAY_SIZE(network_drivers); i++) {
        if (network_drivers[i] == driver)
            return false;
        if (!network_drivers[i]) {
            network_drivers[i] = driver;
            return true;
        }
    }
    return false;
}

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

/* USB 2.0 chapter 11. A child keeps the root port for physical disconnect
 * checks, but has its own address and periodic slot. */
struct usb_hub {
    usb_device_t *root;
    unsigned ports, seen;
    usb_device_t children[];
};

enum {
    PORT_CONNECTED = 1, PORT_ENABLED = 2, PORT_OVERCURRENT = 8, PORT_RESETTING = 16,
    PORT_LOW_SPEED = 512, CONNECTION_CHANGED = 1 << 16, RESET_CHANGED = 1 << 20,
    ENABLE_PORT = 1, RESET_PORT = 4, POWER_PORT = 8, CLEAR_CONNECTION = 16, CLEAR_RESET = 20
};

static bool hub_feature(usb_device_t *hub, unsigned port, unsigned feature, bool set)
{
    return hub->ops->control(hub, (usb_setup_t){0x23, set ? 3 : 1, feature, port, 0}, NULL);
}

static bool hub_status(usb_device_t *hub, unsigned port, uint32_t *status)
{
    return hub->ops->control(hub, (usb_setup_t){0xa3, 0, 0, port, 4}, status);
}

static bool hub_start(usb_device_t *d, usb_hub_t **slot, unsigned configuration)
{
    uint8_t desc[7];
    if (!slot || *slot || d->speed != 1 ||
        !d->ops->control(d, (usb_setup_t){0, 9, configuration, 0, 0}, NULL) ||
        !d->ops->control(d, (usb_setup_t){0xa0, 6, 0x2900, 0, sizeof(desc)}, desc) ||
        desc[0] < 9 || desc[1] != 0x29 || !desc[2] || desc[2] > USB_HUB_PORTS)
        return false;
    unsigned ports = desc[2];
    usb_hub_t *hub = kcalloc(1, sizeof(*hub) + ports * sizeof(usb_device_t));
    if (!hub)
        return false;
    for (unsigned i = 1; i <= ports; i++) {
        if (!hub_feature(d, i, POWER_PORT, true)) {
            while (--i)
                hub_feature(d, i, POWER_PORT, false);
            kfree(hub);
            return false;
        }
    }
    timer_sleep(2 * desc[5] + 10);
    hub->root = d;
    hub->ports = ports;
    *slot = hub;
    klog("[%s] full-speed hub, %u ports\n", d->ops->name, ports);
    return true;
}

static bool hub_reset(usb_device_t *d, unsigned port, uint32_t *status)
{
    timer_sleep(100);
    if (!hub_feature(d, port, RESET_PORT, true))
        return false;
    for (unsigned n = 0; n < 20; n++) {
        timer_sleep(10);
        if (!hub_status(d, port, status) || !(*status & PORT_CONNECTED) ||
            (*status & (PORT_OVERCURRENT | CONNECTION_CHANGED)))
            return false;
        if ((*status & (RESET_CHANGED | PORT_RESETTING | PORT_ENABLED)) ==
            (RESET_CHANGED | PORT_ENABLED)) {
            if (!hub_feature(d, port, CLEAR_RESET, false))
                return false;
            timer_sleep(10);
            return true;
        }
    }
    return false;
}

void usb_hub_scan(usb_hub_t **slot, unsigned roots, void (*retire)(usb_device_t *))
{
    usb_hub_t *hub = *slot;
    if (!hub)
        return;
    usb_device_t *d = hub->root;
    bool connected = d->ops->connected(d), active = false;
    for (unsigned i = 0; i < hub->ports; i++) {
        unsigned port = i + 1, bit = 1u << i;
        usb_device_t *child = &hub->children[i];
        if (child->offline) {
            if (child->address)
                retire(child);
            *child = (usb_device_t){0};
        }
        uint32_t status = 0;
        if (connected && !hub_status(d, port, &status))
            break; /* one bounded timeout per scan if the hub stops responding */
        if (child->ops) {
            /* usb_poll owns removal and may still hold a busy disk. */
            active = true;
            if ((status & (CONNECTION_CHANGED | PORT_OVERCURRENT | PORT_CONNECTED | PORT_ENABLED)) !=
                (PORT_CONNECTED | PORT_ENABLED))
                child->lost = true;
            continue;
        }
        if (!(status & PORT_CONNECTED) || (status & PORT_OVERCURRENT)) {
            hub->seen &= ~bit;
            continue;
        }
        if (status & CONNECTION_CHANGED) {
            if (!hub_feature(d, port, CLEAR_CONNECTION, false))
                continue;
        } else if (hub->seen & bit)
            continue;
        hub->seen |= bit;
        if (hub_reset(d, port, &status)) {
            *child = (usb_device_t){.ops = d->ops, .host = d->host, .port = d->port,
                                    .ep0 = 8, .speed = status & PORT_LOW_SPEED ? 2 : 1};
            if (usb_enumerate(child, roots + port))
                continue;
            child->offline = true;
        }
        /* Do not leave a failed device responding at the default address. */
        hub_feature(d, port, ENABLE_PORT, false);
    }
    if (!connected && !active) {
        d->offline = true;
        *slot = NULL;
        kfree(hub);
    }
}

static bool enumerate(usb_device_t *d, unsigned address, usb_hub_t **hub)
{
    uint8_t data[512] = {0};
    const usb_ops_t *ops = d->ops;
    if (!ops->control(d, (usb_setup_t){0x80, 6, 0x100, 0, 8}, data) ||
        data[0] != 18 || data[1] != 1)
        return false;
    bool is_hub = data[4] == 9;
    unsigned device_class = data[4];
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
        (data[2] | data[3] << 8) != setup.length || !data[5])
        return false;
    if (is_hub)
        return hub_start(d, hub, data[5]);
    if (!endpoints(d, data, setup.length)) {
        if (d->ops->iso && d->speed == 1 && !device_class && setup.length >= 18 &&
            data[9] == 9 && data[10] == 4 && data[14] == 1 && data[15] == 1)
            d->audio = true;
        else if ((device_class == 2 || device_class == 255) && d->ops->frame)
            d->network = device_class;
        else if (!device_class && d->ops->frame && setup.length >= 18 &&
                 data[4] == 1 && data[9] == 9 && data[10] == 4 && data[14] == 255)
            d->network = 255; /* Class defined by the sole interface. */
        else
            return false;
        /* Boot devices can precede the system volume and class module.
         * Defer configuration until the first BSP poll after discovery. */
        d->next = devices;
        devices = d;
        return true;
    }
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

bool usb_enumerate_root(usb_device_t *d, usb_hub_t **hub)
{
    return enumerate(d, d->port + 1, hub);
}

bool usb_enumerate(usb_device_t *d, unsigned address)
{
    return enumerate(d, address, NULL);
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
        if (!d->offline && (d->network || (d->hid && !d->irq_input)))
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
            if (d->audio) {
                if (!speaker && pcm && pcm->probe(d))
                    speaker = d;
                if (speaker == d && pcm->healthy()) {
                    link = &d->next;
                    continue;
                }
            } else if (d->network) {
                /* Do not give an old transaction the replacement adapter. */
                if (!adapter && network_drivers[0] && net_async_busy()) {
                    link = &d->next;
                    continue;
                }
                if (!adapter) {
                    for (unsigned i = 0; i < ARRAY_SIZE(network_drivers); i++) {
                        const usb_network_t *driver = network_drivers[i];
                        if (driver && driver->device_class == d->network && driver->probe(d)) {
                            network = driver;
                            adapter = d;
                            net_link_changed();
                            break;
                        }
                    }
                }
                if (adapter == d && d->ops->poll(d, NULL) >= 0) {
                    int change = network->service ? network->service() : 0;
                    if (change > 0)
                        net_link_changed();
                    if (change >= 0) {
                        link = &d->next;
                        continue;
                    }
                }
            } else if (!d->hid) {
                link = &d->next;
                continue;
            } else {
                int n = d->ops->poll(d, data);
                if (n >= 0) {
                    if (n)
                        report(d, data, n);
                    link = &d->next;
                    continue;
                }
            }
        }
        *link = d->next;
        d->offline = true;
        if (d->audio) {
            if (speaker == d) {
                pcm->remove();
                speaker = NULL;
                klog("[%s] audio device removed\n", d->ops->name);
            }
            continue;
        } else if (d->network) {
            if (adapter == d) {
                network->remove();
                adapter = NULL;
                network = NULL;
                net_link_changed();
                klog("[%s] network device removed\n", d->ops->name);
            }
            continue;
        } else if (d->disk) {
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
