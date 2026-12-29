/* AX88772A, internal MII only. The later B changes both the burst
 * control and the receive headers, despite similar USB descriptors. */
#include "../usb/host.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    SW_MII = 6, READ_MII = 7, WRITE_MII = 8, MANAGEMENT = 9, HW_MII = 10,
    RX_CTL = 0x10, NODE = 0x13, PHY_ID = 0x19, MEDIUM = 0x1b,
    RESET = 0x20, SELECT = 0x22, INTERNAL = 16, BURST = 2048, MAX_FRAME = 1514
};

static usb_device_t *adapter;
static uint8_t mac[6], *rx;
static unsigned first, end, medium;
static uint64_t next_check;

static bool write_reg(unsigned command, unsigned value)
{
    return adapter->ops->control(adapter, (usb_setup_t){0x40, command, value, 0, 0}, NULL);
}

static bool read_reg(unsigned command, void *data, unsigned length)
{
    return adapter->ops->control(adapter, (usb_setup_t){0xc0, command, 0, 0, length}, data);
}

static bool own_mii(void)
{
    uint8_t state;
    if (!write_reg(SW_MII, 0))
        return false;
    for (unsigned i = 0; i < 10; i++) {
        if (!read_reg(MANAGEMENT, &state, 1))
            break;
        if ((state & 0x71) == 0x11)
            return true;
    }
    write_reg(HW_MII, 0);
    return false;
}

static bool phy_read(unsigned reg, uint16_t *v)
{
    return adapter->ops->control(adapter, (usb_setup_t){0xc0, READ_MII, INTERNAL, reg, 2}, v);
}

static bool phy_write(unsigned reg, uint16_t v)
{
    return adapter->ops->control(adapter, (usb_setup_t){0x40, WRITE_MII, INTERNAL, reg, 2}, &v);
}

static bool start_phy(void)
{
    uint8_t id[2], state;
    if (!read_reg(MANAGEMENT, &state, 1) || (state & 0x70) != 0x10 ||
        !read_reg(PHY_ID, id, 2) || id[1] != INTERNAL ||
        !read_reg(NODE, mac, 6) || (mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0", 6))
        return false;
    if (!write_reg(RX_CTL, 0) || !write_reg(SELECT, 0x11) || !write_reg(RESET, 0x40))
        return false;
    timer_sleep(1);
    if (!write_reg(RESET, 0))
        return false;
    timer_sleep(180);
    if (!write_reg(RESET, 0x28))
        return false;
    timer_sleep(20);
    if (!own_mii())
        return false;
    uint16_t high, low;
    bool ok = phy_read(2, &high) && phy_read(3, &low) && high == 0x003b && low == 0x1861 &&
              phy_write(4, 0x01e1) && phy_write(0, 0x1200);
    return write_reg(HW_MII, 0) && ok;
}

/* Only the BSP issues control requests. Read BMSR twice for latched loss. */
static int service(void)
{
    uint64_t now = timer_ticks();
    if (now < next_check)
        return 0;
    next_check = now + 500;
    if (!own_mii())
        return -1;
    uint16_t status, partner = 0;
    bool ok = phy_read(1, &status) && phy_read(1, &status) && status != 0xffff;
    if (ok && (status & 0x24) == 0x24)
        ok = phy_read(5, &partner) && partner != 0xffff;
    if (!write_reg(HW_MII, 0) || !ok)
        return -1;
    unsigned mode = 0;
    if (partner & 0x1e0) {
        bool fast = partner & 0x180;
        mode = 0x104 | (fast ? 0x200 : 0) | ((partner & (fast ? 0x100 : 0x40)) ? 2 : 0);
    }
    if (mode == medium)
        return 0;
    if (!write_reg(RX_CTL, 0) || !write_reg(MEDIUM, mode ? mode : 4) ||
        (mode && !write_reg(RX_CTL, 0x8a))) /* 2 KiB bursts, broadcast and multicast */
        return -1;
    bool saved = irq_save();
    first = end = 0;
    medium = mode;
    irq_restore(saved);
    return 1;
}

static bool available(void) { return adapter && medium; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    if (!data || length < 14 || length > MAX_FRAME)
        return false;
    uint8_t tx[4 + MAX_FRAME + 4];
    uint16_t header[] = {length, ~length};
    memcpy(tx, header, 4);
    memcpy(tx + 4, data, length);
    unsigned bytes = length + 4;
    if (!(bytes % 512)) {
        memcpy(tx + bytes, "\0\0\xff\xff", 4);
        bytes += 4;
    }
    bool saved = irq_save();
    bool sent = available() && adapter->ops->frame(adapter, tx, bytes, false) == (int)bytes;
    irq_restore(saved);
    return sent;
}

static size_t receive(void *data, size_t capacity)
{
    bool saved = irq_save();
    unsigned result = 0;
    if (!available() || !data)
        goto done;
    if (first == end) {
        int n = adapter->ops->frame(adapter, rx, BURST, true);
        if (n <= 0 || n > BURST)
            goto done;
        first = 0;
        end = n;
    }
    if (end - first >= 4) {
        uint16_t header[2];
        memcpy(header, rx + first, 4);
        unsigned n = header[0] & 0x7ff;
        first += 4;
        if (((header[0] ^ header[1]) & 0x7ff) == 0x7ff &&
            n >= 14 && n <= MAX_FRAME && n <= end - first) {
            if (n <= capacity) {
                memcpy(data, rx + first, n);
                result = n;
            }
            first += MIN((n + 1) & ~1u, end - first);
            goto done;
        }
    }
    first = end; /* bad length, truncated burst or terminator */
done:
    irq_restore(saved);
    return result;
}

static void disconnect(void)
{
    bool saved = irq_save();
    ethernet_attach(NULL);
    adapter = NULL;
    medium = first = end = 0;
    irq_restore(saved);
    kfree(rx);
    rx = NULL;
}

static bool probe(usb_device_t *d)
{
    static const ethernet_backend_t backend = {available, address, send, receive};
    static const uint8_t interface[] = {9, 4, 0, 0, 3, 255, 255, 0};
    uint8_t buf[39];
    if (adapter || ethernet_available() || wifi_present() || d->speed != 3 ||
        !d->ops->control(d, (usb_setup_t){0x80, 6, 0x100, 0, 18}, buf) ||
        buf[0] != 18 || buf[1] != 1 || buf[4] != 255 || buf[17] != 1 ||
        memcmp(buf + 8, "\x95\x0b\x20\x77\x01\x00", 6) ||
        !d->ops->control(d, (usb_setup_t){0x80, 6, 0x200, 0, 9}, buf) ||
        buf[2] != sizeof(buf) || buf[3] ||
        !d->ops->control(d, (usb_setup_t){0x80, 6, 0x200, 0, sizeof(buf)}, buf) ||
        memcmp(buf, "\x09\x02\x27\x00\x01\x01", 6) ||
        memcmp(buf + 9, interface, sizeof(interface)) ||
        memcmp(buf + 18, "\x07\x05\x81\x03\x08\x00", 6) ||
        memcmp(buf + 25, "\x07\x05\x82\x02\x00\x02", 6) ||
        memcmp(buf + 32, "\x07\x05\x03\x02\x00\x02", 6))
        return false;
    d->in = (usb_endpoint_t){.number = 2, .packet = 512};
    d->out = (usb_endpoint_t){.number = 3, .packet = 512};
    rx = kmalloc(BURST);
    if (!rx)
        return false;
    if (!d->ops->configure(d) || !d->ops->control(d, (usb_setup_t){0, 9, 1, 0, 0}, NULL))
        goto fail;
    adapter = d;
    if (!start_phy()) {
        d->ops->control(d, (usb_setup_t){0, 9, 0, 0, 0}, NULL);
        adapter = NULL;
        goto fail;
    }
    next_check = 0;
    ethernet_attach(&backend);
    klog("[asix] AX88772A, internal PHY, waiting for link\n");
    return true;
fail:
    kfree(rx);
    rx = NULL;
    return false;
}

static bool init(void)
{
    static const usb_network_t driver = {probe, disconnect, service, 255};
    return usb_network_bind(&driver);
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, init, cleanup};
