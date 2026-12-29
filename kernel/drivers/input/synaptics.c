/* Synaptics PS/2 Interfacing Guide 511-000275-01 Rev B. Only the new
 * six-byte W format can carry both pad and guest pointer reports. */
#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/device/input.h>
#include <ciel/lib/string.h>

static const ps2_aux_t *aux;
static uint8_t capabilities, guest;
static unsigned bytes;
static uint8_t packet[6];

static bool argument(unsigned value)
{
    for (int i = 6; i >= 0; i -= 2)
        if (!aux->command(0xe8) || !aux->command((value >> i) & 3))
            return false;
    return true;
}

static bool query(unsigned id, uint8_t result[3])
{
    if (!argument(id) || !aux->command(0xe9))
        return false;
    for (unsigned i = 0; i < 3; i++) {
        int v = aux->read();
        if (v < 0)
            return false;
        result[i] = v;
    }
    return true;
}

static bool configure(void)
{
    uint8_t data[3];
    if (!query(3, data) || !(data[2] & 0x80) || !query(2, data) ||
        data[1] != 0x47 || !(data[0] & 0x80))
        return false;
    capabilities = data[2];
    return argument(0xc1) && aux->command(0xf3) && aux->command(20) &&
           query(1, data) && data[1] == 0x47 && (data[2] & 0xc1) == 0xc1;
}

static void passthrough(uint8_t flags, uint8_t x, uint8_t y, unsigned buttons)
{
    static int scroll;
    if ((flags & 0xc8) != 8)
        return;
    guest = flags & 7;
    int dx = x - ((flags & 16) ? 256 : 0);
    int dy = y - ((flags & 32) ? 256 : 0);
    if (guest & MOUSE_MIDDLE) {
        scroll += dy;
        aux->report(0, 0, scroll / 12, buttons | guest);
        scroll %= 12;
    } else {
        scroll = 0;
        aux->report(dx, -dy, 0, buttons | guest);
    }
}

static void contact(int x, int y, unsigned pressure, unsigned buttons, bool two)
{
    static int last_x, last_y, fraction_x, fraction_y, travel;
    static bool touching, scrolling, tap;
    static uint64_t down;
    int dx = 0, dy = 0, wheel = 0;
    uint64_t now = timer_ticks();
    if (pressure < (touching ? 20u : 30u)) {
        if (touching && tap && !buttons && !guest && now - down <= 200)
            aux->report(0, 0, 0, MOUSE_LEFT);
        touching = false;
    } else {
        if (!touching) {
            down = now;
            travel = 0;
            tap = !buttons && !guest && !two;
            scrolling = two || x >= 5200;
            fraction_x = fraction_y = 0;
        } else {
            int mx = x - last_x, my = last_y - y;
            if (tap)
                travel += (mx < 0 ? -mx : mx) + (my < 0 ? -my : my);
            if (travel > 90 || two || buttons || guest)
                tap = false;
            if (two && !scrolling) {
                scrolling = true;
                fraction_y = 0;
            } else if (scrolling) {
                fraction_y -= my;
                wheel = fraction_y / 160;
                fraction_y %= 160;
            } else {
                fraction_x += mx;
                fraction_y += my;
                dx = fraction_x / 8;
                dy = fraction_y / 8;
                fraction_x %= 8;
                fraction_y %= 8;
            }
        }
        touching = true;
        last_x = x;
        last_y = y;
    }
    aux->report(dx, dy, wheel, buttons | guest);
}

static void decode(uint8_t byte)
{
    if (bytes == 3 && (byte & 0xc8) != 0xc0)
        bytes = 0;
    if (!bytes && (byte & 0xc8) != 0x80)
        return;
    packet[bytes++] = byte;
    if (bytes != 6)
        return;
    bytes = 0;
    unsigned w = ((packet[0] & 0x30) >> 2) | ((packet[0] & 4) >> 1) | ((packet[3] & 4) >> 2);
    unsigned buttons = packet[0] & 3;
    if (w == 3 && (capabilities & 0x80))
        passthrough(packet[1], packet[4], packet[5], buttons);
    else if (w != 2 && w != 3) {
        int x = ((packet[3] & 16) << 8) | ((packet[1] & 15) << 8) | packet[4];
        int y = ((packet[3] & 32) << 7) | ((packet[1] & 240) << 4) | packet[5];
        contact(x, y, packet[2], buttons, w <= 1 && (capabilities & 2));
    }
}

static bool match(const kernel_device_t *dev) { return !strcmp(dev->name, "ps2:synaptics"); }
static bool probe(kernel_device_t *dev)
{
    aux = dev->bus_data;
    return aux->install(configure, decode);
}

static kernel_driver_t driver = {
    .name = "synaptics", .bus = DEVICE_BUS_PS2, .match = match, .probe = probe
};
DEVICE_MODULE(driver, INIT_DRIVERS);
