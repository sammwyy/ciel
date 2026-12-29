/* USB-IF CDC ECM 1.2. One communication interface and its Union slave.
 * Never send Ethernet frames to a vendor-specific or RNDIS interface. */
#include "../usb/host.h"
#include <arch/io.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

typedef struct {
    unsigned control, data, alt, string;
    usb_endpoint_t in, out;
} ecm_t;

static usb_device_t *adapter;
static uint8_t mac[6];

static bool parse(ecm_t *e, const uint8_t *config, unsigned length, unsigned packet)
{
    bool control = false, data = false, master = false, slave = false;
    for (unsigned i = 9; i < length; i += config[i]) {
        const uint8_t *p = config + i;
        if (p[0] < 2 || p[0] > length - i)
            return false;
        if (p[1] == 4) {
            if (p[0] < 9)
                return false;
            control = !p[3] && p[5] == 2 && p[6] == 6 && !p[7];
            data = slave && p[2] == e->data && p[4] == 2 && p[5] == 10 && !p[6] && !p[7];
            if (control) {
                if (master)
                    return false;
                master = true;
                e->control = p[2];
            } else if (data) {
                if (e->in.number || e->out.number)
                    return false;
                e->alt = p[3];
            }
        } else if (control && p[1] == 0x24) {
            if (p[0] < 3)
                return false;
            if (p[2] == 6) {
                if (p[0] != 5 || slave || p[3] != e->control || p[3] == p[4])
                    return false;
                slave = true;
                e->data = p[4];
            } else if (p[2] == 15) {
                if (p[0] != 13 || e->string || !p[3] || (p[8] | p[9] << 8) < 1514)
                    return false;
                e->string = p[3];
            }
        } else if (data && p[1] == 5) {
            if (p[0] < 7 || (p[2] & 0x70) || !(p[2] & 15) || p[3] != 2 ||
                (unsigned)(p[4] | p[5] << 8) != packet)
                return false;
            usb_endpoint_t *ep = p[2] & 128 ? &e->in : &e->out;
            if (ep->number)
                return false;
            ep->number = p[2] & 15;
            ep->packet = packet;
        }
    }
    return e->string && e->in.number && e->out.number;
}

static bool station(usb_device_t *d, unsigned index)
{
    uint8_t desc[26];
    if (!d->ops->control(d, (usb_setup_t){0x80, 6, 0x300, 0, 4}, desc) ||
        desc[0] < 4 || desc[1] != 3)
        return false;
    unsigned lang = desc[2] | desc[3] << 8;
    if (!d->ops->control(d, (usb_setup_t){0x80, 6, 0x300 | index, lang, 26}, desc) ||
        desc[0] != 26 || desc[1] != 3)
        return false;
    unsigned any = 0;
    for (unsigned i = 0; i < 12; i++) {
        unsigned c = desc[2 + 2*i];
        if (desc[3 + 2*i])
            return false;
        unsigned nibble;
        if (c >= '0' && c <= '9')
            nibble = c - '0';
        else if ((c | 32) >= 'a' && (c | 32) <= 'f')
            nibble = (c | 32) - 'a' + 10;
        else
            return false;
        mac[i / 2] = i & 1 ? mac[i / 2] | nibble : nibble << 4;
        any |= nibble;
    }
    return any && !(mac[0] & 1);
}

static bool available(void) { return adapter != NULL; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    if (!data || length < 14 || length > 1514)
        return false;
    bool saved = irq_save();
    bool ok = adapter && adapter->ops->frame(adapter, (void *)data, length, false) > 0;
    irq_restore(saved);
    return ok;
}

static size_t receive(void *data, size_t capacity)
{
    bool saved = irq_save();
    int n = adapter && data ? adapter->ops->frame(adapter, data, capacity, true) : 0;
    irq_restore(saved);
    return n >= 14 && n <= 1514 ? n : 0;
}

static bool probe(usb_device_t *d)
{
    static const ethernet_backend_t backend = {available, address, send, receive};
    uint8_t buf[512];
    if (ethernet_available() || wifi_present() || (d->speed != 1 && d->speed != 3) ||
        !d->ops->control(d, (usb_setup_t){0x80, 6, 0x100, 0, 18}, buf) ||
        buf[0] != 18 || buf[1] != 1 || buf[17] > 8)
        return false;
    unsigned count = buf[17];
    for (unsigned i = 0; i < count; i++) {
        usb_setup_t get = {0x80, 6, 0x200 | i, 0, 9};
        if (!d->ops->control(d, get, buf) || buf[0] != 9 || buf[1] != 2)
            return false;
        get.length = buf[2] | buf[3] << 8;
        if (get.length < 9 || get.length > sizeof(buf))
            continue;
        if (!d->ops->control(d, get, buf) || buf[0] != 9 || buf[1] != 2 ||
            (buf[2] | buf[3] << 8) != get.length || !buf[5])
            return false;
        ecm_t e = {0};
        if (!parse(&e, buf, get.length, d->speed == 1 ? 64 : 512))
            continue;
        d->in = e.in;
        d->out = e.out;
        if (!station(d, e.string) || !d->ops->configure(d) ||
            !d->ops->control(d, (usb_setup_t){0, 9, buf[5], 0, 0}, NULL))
            return false;
        if ((e.alt && !d->ops->control(d, (usb_setup_t){1, 11, e.alt, e.data, 0}, NULL)) ||
            !d->ops->control(d, (usb_setup_t){0x21, 0x43, 0x1c, e.control, 0}, NULL)) {
            d->ops->control(d, (usb_setup_t){0, 9, 0, 0, 0}, NULL);
            return false;
        }
        adapter = d;
        ethernet_attach(&backend);
        klog("[ecm ] configuration %u, data %u alt %u, MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
             buf[5], e.data, e.alt, mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        return true;
    }
    return false;
}

static void disconnect(void)
{
    adapter = NULL;
    ethernet_attach(NULL);
}

static bool init(void)
{
    static const usb_network_t driver = {probe, disconnect};
    return !ethernet_available() && !wifi_present() && usb_network_register(&driver);
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, init, cleanup};
