/* Drive the real query sequence and IRQ decoder without an i8042. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../kernel/drivers/input/synaptics.c"

static unsigned ticks, offset, commands, reports;
static int response[] = {0, 0, 128, 128, 0x47, 130, 0x3b, 0x47, 0xc1};
static uint8_t written[48];
static int dx, dy, wheel;
static unsigned buttons, presses;
static void (*handler)(uint8_t);

uint64_t timer_ticks(void) { return ticks; }
bool driver_register(kernel_driver_t *d) { abort(); }
void klog(const char *format, ...) { abort(); }
static bool command(uint8_t byte)
{
    assert(commands < sizeof(written));
    written[commands++] = byte;
    return true;
}
static int read_byte(void)
{
    assert(offset < ARRAY_SIZE(response));
    return response[offset++];
}
static bool install(bool (*configure_pad)(void), void (*fn)(uint8_t))
{
    offset = commands = 0;
    handler = configure_pad() ? fn : NULL;
    return handler != NULL;
}
static void report(int x, int y, int z, uint8_t state)
{
    dx = x;
    dy = y;
    wheel = z;
    presses += (state & 1) && !(buttons & 1);
    buttons = state;
    reports++;
}
static void feed(const uint8_t packet[6])
{
    for (unsigned i = 0; i < 6; i++)
        handler(packet[i]);
    ticks += 12;
}

int main(void)
{
    assert(!trackpoint_identify(command, read_byte) && written[0] == 0xe1);
    response[0] = 1;
    response[1] = 12;
    offset = 0;
    assert(trackpoint_identify(command, read_byte));
    response[1] = -1;
    offset = 0;
    assert(!trackpoint_identify(command, read_byte));
    response[0] = response[1] = 0;
    ps2_aux_t port = {command, read_byte, install, report};
    kernel_device_t device = {.name = "ps2:synaptics", .bus_data = &port};
    assert(driver.match(&device));
    response[2] = 0;
    assert(!probe(&device) && !handler && commands == 9);
    response[2] = 128;
    response[8] = -1;
    assert(!probe(&device) && !handler);
    response[8] = 0xc1;
    assert(probe(&device));
    uint8_t set_mode[] = {0xe8, 3, 0xe8, 0, 0xe8, 0, 0xe8, 1, 0xf3, 20};
    assert(!memcmp(written + 18, set_mode, sizeof(set_mode)));
    handler(0x90);
    handler(0);
    handler(0);
    handler(0);
    assert(!reports);
    feed((uint8_t[]){0x90, 0x78, 40, 0xc0, 10, 20});
    feed((uint8_t[]){0x90, 0x78, 40, 0xc0, 90, 4});
    assert(dx == 10 && dy == 2);
    feed((uint8_t[]){0x90, 0, 0, 0xc0, 0, 0});
    assert(!presses);
    feed((uint8_t[]){0x90, 0x78, 40, 0xc0, 10, 20});
    feed((uint8_t[]){0x90, 0, 0, 0xc0, 0, 0});
    assert(presses == 1 && !buttons);
    feed((uint8_t[]){0x80, 0x78, 40, 0xc0, 10, 20});
    feed((uint8_t[]){0x80, 0x78, 40, 0xc0, 10, 185});
    assert(!dx && !dy && wheel == 1);
    feed((uint8_t[]){0x84, 0x19, 0, 0xc4, 253, 1});
    assert(dx == -3 && dy == -1 && buttons == 1);
    feed((uint8_t[]){0x92, 0, 0, 0xc2, 0, 0});
    assert(buttons == 3);
    feed((uint8_t[]){0x84, 0x0c, 0, 0xc4, 8, 12});
    assert(!dx && !dy && wheel == 1);
    feed((uint8_t[]){0x84, 0x2c, 0, 0xc4, 8, 249});
    assert(!dx && !dy && !wheel);
    feed((uint8_t[]){0x84, 0x2c, 0, 0xc4, 8, 251});
    assert(!dx && !dy && wheel == -1);
    feed((uint8_t[]){0x84, 8, 0, 0xc4, 9, 8});
    assert(dx == 9 && dy == -8 && !wheel && !buttons);
    puts("Synaptics query, resynchronization, tap, scrolling and guest packets: OK");
}
