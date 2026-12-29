/* RTL8152B 4c10, high-speed vendor configuration. Disable aggregation
 * so each transfer fits one half of the xHCI slot's bounce page. */
#include "../usb/host.h"
#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/net/ethernet.h>
#include <ciel/net/wifi.h>

enum {
    PLA = 0x100, USB = 0, BYTE = 0x11, WORD = 0x33, DWORD = 0xff,
    ID = 0xc000, FILTER = 0xc010, MAX_RX = 0xc016, FMC = 0xc0b4,
    TX_CTRL = 0xe610, VERSION = 0xe612, COMMAND = 0xe813, OOB = 0xe84f,
    GATE = 0xe85a, PHY_PAGE = 0xe86c, LIST = 0xe8de, STATUS = 0xe908,
    USB_CTRL = 0xd406, RX_HEADER = 24, RX_BYTES = 2048, MAX_FRAME = 1514
};

static usb_device_t *adapter;
static uint8_t mac[8], *rx;
static uint64_t next_check;
static bool linked;

/* Request 5 always transfers aligned little-endian dwords. The low
 * index byte selects writable lanes at both ends of the transfer. */
static bool read_reg(unsigned space, unsigned reg, uint32_t *value)
{
    usb_setup_t setup = {0xc0, 5, reg & ~3u, space, 4};
    if (!adapter->ops->control(adapter, setup, value))
        return false;
    *value >>= 8 * (reg & 3);
    return true;
}

static bool write_reg(unsigned space, unsigned reg, unsigned lanes, uint32_t value)
{
    unsigned offset = reg & 3;
    usb_setup_t setup = {0x40, 5, reg & ~3u, space | (lanes << offset), 4};
    value <<= 8 * offset;
    return adapter->ops->control(adapter, setup, &value);
}

static bool update(unsigned space, unsigned reg, unsigned lanes, unsigned clear, unsigned set)
{
    uint32_t value;
    return read_reg(space, reg, &value) &&
           write_reg(space, reg, lanes, (value & ~clear) | set);
}

static bool wait_bits(unsigned reg, unsigned mask, unsigned expected)
{
    uint32_t value;
    for (unsigned i = 0; i < 100; i++) {
        if (!read_reg(PLA, reg, &value))
            break;
        if ((value & mask) == expected)
            return true;
        timer_sleep(2);
    }
    return false;
}

static bool start(void)
{
    /* Exit link-down power saving before rebuilding the receive lists. */
    if (!write_reg(PLA, PHY_PAGE, WORD, 0x2000) ||
        !write_reg(PLA, 0xb010, WORD, 0x310))
        return false;
    timer_sleep(20);
    if (!update(USB, 0xd800, WORD, 0x100, 0) ||
        !update(USB, 0xd432, WORD, 1, 0) ||
        !update(PLA, 0xe84c, WORD, 0, 0xc0) ||
        !update(PLA, 0xe0c0, DWORD, 0x0f0f0f0f, 0x07014f07) ||
        !write_reg(PLA, 0xe022, WORD, 15) ||
        !update(PLA, GATE, WORD, 0, 8) ||
        !update(PLA, FILTER, DWORD, 0x3f, 0) ||
        !update(PLA, 0xc0bc, WORD, 0x80ff, 0) ||
        !write_reg(PLA, 0xe428, WORD, 0x10) ||
        !write_reg(PLA, 0xd2e8, WORD, 0) ||
        !write_reg(PLA, 0xd2cc, DWORD, 0) ||
        !write_reg(PLA, COMMAND, BYTE, 0) ||
        !update(PLA, OOB, BYTE, 0x80, 0) ||
        !update(PLA, LIST, WORD, 0x4000, 0) || !wait_bits(OOB, 2, 2) ||
        !update(PLA, LIST, WORD, 0, 0x8000) || !wait_bits(OOB, 2, 2) ||
        !write_reg(PLA, COMMAND, BYTE, 0x10) || !wait_bits(COMMAND, 0x10, 0))
        return false;

    /* High-speed FIFO credits, untagged frames, no checksum offload. */
    uint32_t control;
    if (!write_reg(PLA, 0xc0a0, DWORD, 0x80002) ||
        !write_reg(PLA, 0xc0a4, DWORD, 0x38) ||
        !write_reg(PLA, 0xc0a8, DWORD, 0x48) ||
        !write_reg(PLA, 0xe618, DWORD, 0x01000008) ||
        !write_reg(USB, 0xd40a, BYTE, 3) ||
        !write_reg(USB, 0xd40c, DWORD, 0x7a120180) ||
        !write_reg(USB, 0xd434, DWORD, 0x101) ||
        !update(USB, USB_CTRL, WORD, 0x80, 0x10) ||
        !read_reg(USB, USB_CTRL, &control) || (control & 0x90) != 0x10 ||
        !update(PLA, 0xe854, WORD, 0x40, 0) ||
        !write_reg(PLA, MAX_RX, WORD, MAX_FRAME + 4) ||
        !update(PLA, TX_CTRL, WORD, 0, 0x80))
        return false;

    /* The OCP window now addresses the internal 10/100 MII. */
    return write_reg(PLA, PHY_PAGE, WORD, 0xa000) &&
           write_reg(PLA, 0xb408, WORD, 0x1e1) &&
           write_reg(PLA, 0xb400, WORD, 0x1200) &&
           update(PLA, FMC, WORD, 1, 0) && update(PLA, FMC, WORD, 0, 1) &&
           write_reg(PLA, COMMAND, BYTE, 12) && wait_bits(COMMAND, 12, 12) &&
           update(PLA, GATE, WORD, 8, 0) && update(PLA, FILTER, DWORD, 0x3f, 0xa);
}

static int service(void)
{
    uint64_t now = timer_ticks();
    if (now < next_check)
        return 0;
    next_check = now + 500;
    uint32_t state;
    if (!read_reg(PLA, STATUS, &state) || (state & 0xff) == 0xff)
        return -1;
    unsigned mode = state & 0x1e;
    bool carrier = mode == 6 || mode == 10;
    if (carrier == linked)
        return 0;
    linked = carrier;
    return 1;
}

static bool available(void) { return adapter && linked; }
static const uint8_t *address(void) { return mac; }

static bool send(const void *data, size_t length)
{
    if (!data || length < 14 || length > MAX_FRAME)
        return false;
    uint8_t packet[8 + MAX_FRAME];
    uint32_t header[] = {0xc0000000u | length, 0};
    memcpy(packet, header, 8);
    memcpy(packet + 8, data, length);
    bool saved = irq_save();
    int n = available() ? adapter->ops->frame(adapter, packet, length + 8, false) : 0;
    irq_restore(saved);
    return n == (int)length + 8;
}

static size_t receive(void *data, size_t capacity)
{
    bool saved = irq_save();
    int bytes = data && available() ? adapter->ops->frame(adapter, rx, RX_BYTES, true) : 0;
    unsigned result = 0;
    if (bytes >= RX_HEADER && bytes <= RX_BYTES) {
        unsigned length = (rx[0] | rx[1] << 8) & 0x7fff;
        /* The reported length includes FCS, but not alignment padding. */
        unsigned size = RX_HEADER + length;
        if (length >= 18 && length <= MAX_FRAME + 4 && length - 4 <= capacity &&
            ((unsigned)bytes == size || (unsigned)bytes == ALIGN_UP(size, 8u))) {
            result = length - 4;
            memcpy(data, rx + RX_HEADER, result);
        }
    }
    irq_restore(saved);
    return result;
}

static void disconnect(void)
{
    bool saved = irq_save();
    usb_device_t *d = adapter;
    ethernet_attach(NULL);
    linked = false;
    adapter = NULL;
    irq_restore(saved);
    if (d->ops->connected(d))
        d->ops->control(d, (usb_setup_t){0, 9, 0, 0, 0}, NULL);
    kfree(rx);
    rx = NULL;
}

static bool probe(usb_device_t *d)
{
    static const ethernet_backend_t backend = {available, address, send, receive};
    static const uint8_t endpoints[] = {
        7, 5, 0x81, 2, 0, 2, 0, 7, 5, 2, 2, 0, 2, 0, 7, 5, 0x83, 3, 2, 0, 8
    };
    uint8_t buf[39] = {0};
    if (adapter || ethernet_available() || wifi_present() || d->speed != 3 ||
        !d->ops->control(d, (usb_setup_t){0x80, 6, 0x100, 0, 18}, buf) ||
        buf[0] != 18 || buf[1] != 1 || buf[4] || buf[5] || buf[6] || buf[7] != 64 ||
        memcmp(buf + 8, "\xda\x0b\x52\x81\x00\x20", 6) || buf[17] != 2 ||
        !d->ops->control(d, (usb_setup_t){0x80, 6, 0x200, 0, sizeof(buf)}, buf) ||
        memcmp(buf, "\x09\x02\x27\x00\x01\x01", 6) ||
        memcmp(buf + 9, "\x09\x04\x00\x00\x03\xff\xff\x00", 8) ||
        memcmp(buf + 18, endpoints, sizeof(endpoints)))
        return false;
    d->in = (usb_endpoint_t){.number = 1, .packet = 512};
    d->out = (usb_endpoint_t){.number = 2, .packet = 512};
    if (!d->ops->configure(d) || !d->ops->control(d, (usb_setup_t){0, 9, 1, 0, 0}, NULL))
        return false;
    adapter = d;
    uint32_t version;
    if (!read_reg(PLA, VERSION, &version) || (version & 0x7cf0) != 0x4c10 ||
        !d->ops->control(d, (usb_setup_t){0xc0, 5, ID, PLA, 8}, mac) ||
        (mac[0] & 1) || !memcmp(mac, "\0\0\0\0\0", 6) ||
        !(rx = kmalloc(RX_BYTES)) || !start()) {
        disconnect();
        return false;
    }
    next_check = 0;
    ethernet_attach(&backend);
    klog("[8152] RTL8152B 4c10, waiting for link\n");
    return true;
}

static bool init(void)
{
    static const usb_network_t driver = {probe, disconnect, service, 255};
    return usb_network_bind(&driver);
}

static void cleanup(void) {}
const module_entry_t ciel_module = {MODULE_ABI, MODULE_BUILD, init, cleanup};
