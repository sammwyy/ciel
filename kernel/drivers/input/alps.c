/* Non-interleaved ALPS v2. Probe again with reporting disabled before
 * using any commands that could change the packet format. */
#include <ciel/device/driver.h>
#include <ciel/device/input.h>
#include <ciel/lib/string.h>
#include "alps.h"
#include "trackpoint.h"

static const ps2_aux_t *aux;
static bool dual;
static uint8_t packet[6];
static unsigned count;

static bool repeat(uint8_t command, unsigned times)
{
    while (times--)
        if (!aux->command(command))
            return false;
    return true;
}

static bool route(bool enter)
{
    if (!repeat(enter ? 0xe7 : 0xe6, 3) || !aux->command(0xf5))
        return false;
    /* DualPoint may forward a pending three-byte stick report. */
    for (unsigned i = 0; i < 3; i++)
        if (aux->read() < 0)
            break;
    return true;
}

static bool status(void)
{
    return aux->command(0xe9) && aux->read() >= 0 && aux->read() >= 0 && aux->read() >= 0;
}

static bool header(uint8_t b)
{
    return dual ? b == 0xff : (b & 0xf8) == 0xf8;
}

static bool absolute(void)
{
    /* Enable the hardware gesture bit, then switch to remote mode so
     * the first six-byte packet can be verified without an IRQ race. */
    if (!status() || !repeat(0xf5, 2) || !aux->command(0xf3) || !aux->command(10) ||
        !repeat(0xf5, 3) || !status() || !repeat(0xf5, 4) || !aux->command(0xf4) ||
        !aux->command(0xf0) || !aux->command(0xeb))
        return false;
    bool valid = true;
    for (unsigned i = 0; i < 6; i++) {
        int b = aux->read();
        if (b < 0)
            return false;
        if (i ? b >= 128 : !header(b))
            valid = false;
    }
    return valid;
}

static bool configure(void)
{
    unsigned model = alps_identify(aux->command, aux->read);
    if (!model)
        return false;
    dual = model == ALPS_DUALPOINT;
    bool ok = (!dual || route(true)) && absolute();
    if (dual && !route(false))
        ok = false;
    count = 0;
    return aux->command(0xea) && ok;
}

static void stick(int dx, int dy, unsigned buttons)
{
    static int remainder;
    int wheel = trackpoint_scroll(&remainder, &dx, &dy, buttons);
    aux->report(dx, dy, wheel, buttons);
}

static void contact(void)
{
    static int last_x, last_y, remainder;
    static bool touching, scrolling;
    int x = packet[1] | ((packet[2] & 0x78) << 4);
    int y = packet[4] | ((packet[3] & 0x70) << 3);
    unsigned buttons = packet[3] & 7, pressure = packet[5];
    if (dual && pressure == 127) {
        if (x < 768 && y < 512)
            stick(x > 383 ? x - 768 : x, y > 255 ? 512 - y : -y, buttons);
        return;
    }
    if (x > 1023 || y > 767)
        return;
    int dx = 0, dy = 0, wheel = 0;
    if (packet[2] & 1)
        buttons |= MOUSE_LEFT;
    if (pressure < (touching ? 25u : 31u)) {
        touching = false;
    } else {
        if (!touching) {
            scrolling = x >= 940;
            remainder = 0;
        } else if (scrolling) {
            remainder += last_y - y;
            wheel = remainder / 32;
            remainder %= 32;
        } else {
            dx = x - last_x;
            dy = y - last_y;
        }
        touching = true;
        last_x = x;
        last_y = y;
    }
    aux->report(dx, dy, wheel, buttons);
}

static void decode(uint8_t b)
{
    /* Only absolute payloads have the invariant that bit 7 is clear.
     * Relative stick deltas can contain any byte, including 0xff. */
    if (count && header(packet[0]) && (b & 128))
        count = 0;
    if (!count && !header(b) && !(dual && (b & 0xc8) == 8))
        return;
    packet[count++] = b;
    if (count == 3 && !header(packet[0])) {
        stick(packet[1] - ((packet[0] & 16) ? 256 : 0),
              ((packet[0] & 32) ? 256 : 0) - packet[2], packet[0] & 7);
        count = 0;
    } else if (count == 6) {
        contact();
        count = 0;
    }
}

static bool match(const kernel_device_t *d) { return !strcmp(d->name, "ps2:alps"); }
static bool probe(kernel_device_t *d)
{
    aux = d->bus_data;
    return aux->install(configure, decode);
}

static kernel_driver_t driver = {
    .name = "alps", .bus = DEVICE_BUS_PS2, .match = match, .probe = probe
};
DEVICE_MODULE(driver, INIT_DRIVERS);
