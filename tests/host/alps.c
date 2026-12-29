/* An i8042 byte stream, including the optional stick packet on either
 * transition into or out of pass-through. No physical port accesses. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../kernel/drivers/input/alps.c"

static int replies[40];
static unsigned pos, length, commands, reports, presses;
static uint8_t writes[64], buttons, fail;
static int dx, dy, wheel;
static void (*handler)(uint8_t);

bool driver_register(kernel_driver_t *d) { abort(); }
void klog(const char *format, ...) { abort(); }

static bool command(uint8_t byte)
{
    assert(commands < sizeof(writes));
    writes[commands++] = byte;
    return !fail || byte != fail;
}

static int read_byte(void)
{
    assert(pos < length);
    return replies[pos++];
}

static bool install(bool (*start)(void), void (*decode_byte)(uint8_t))
{
    pos = commands = 0;
    handler = start() ? decode_byte : NULL;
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

static void feed(unsigned x, unsigned y, unsigned z, unsigned state, bool gesture)
{
    handler(0xff);
    handler(x & 127);
    handler(((x >> 7) << 3) | gesture);
    handler(((y >> 7) << 4) | 8 | state);
    handler(y & 127);
    handler(z);
}

int main(void)
{
    ps2_aux_t port = {command, read_byte, install, report};
    kernel_device_t device = {.name = "ps2:alps", .bus_data = &port};
    assert(driver.match(&device));
    int script[] = {
        0, 0, 100, 0x53, 2, 10,
        0, 0, 100, 0, 0, 10, 0xf8, 0, 0, 8, 0, 0
    };
    memcpy(replies, script, sizeof(script));
    length = ARRAY_SIZE(script);
    replies[1] = -1;
    assert(!probe(&device) && !handler && commands == 6);
    replies[1] = 0;
    replies[3] = 0x73;
    replies[5] = 0x64;
    assert(!probe(&device) && !handler && commands == 12); /* ambiguous v3/v4 */
    replies[3] = 0x53;
    replies[5] = 10;
    replies[12] = 8;
    assert(!probe(&device) && !handler && writes[commands - 1] == 0xea);
    replies[12] = 0xf8;
    assert(probe(&device) && pos == length);
    const uint8_t queries[] = {0xe8, 0, 0xe6, 0xe6, 0xe6, 0xe9, 0xe8, 0, 0xe7, 0xe7, 0xe7, 0xe9};
    assert(!memcmp(writes, queries, sizeof(queries)));
    handler(8);
    handler(1);
    handler(1);
    assert(!reports);
    handler(0xf8);
    handler(0);
    handler(0x80); /* corrupt frame */
    feed(100, 100, 40, 2, false);
    feed(128, 85, 26, 2, false);
    assert(reports == 2 && dx == 28 && dy == -15 && buttons == 2);
    feed(128, 85, 0, 0, true);
    feed(128, 85, 0, 0, true);
    feed(128, 85, 0, 0, false);
    assert(presses == 1 && !buttons);
    feed(960, 90, 40, 0, false);
    feed(950, 128, 40, 0, false);
    assert(!dx && !dy && wheel == -1);
    feed(0, 0, 0, 0, false);

    int dell[] = {0, 0, 10, 0x22, 2, 20, 8, 0, 0, 0, 0, 100, 0, 0, 10,
                  0xff, 0, 0, 8, 0, 0, -1};
    memcpy(replies, dell, sizeof(dell));
    length = ARRAY_SIZE(dell);
    fail = 0xf0;
    assert(!probe(&device) && !handler);
    assert(!memcmp(writes + commands - 5, "\xe6\xe6\xe6\xf5\xea", 5));
    fail = 0;
    assert(probe(&device) && pos == length);
    assert(!memcmp(writes + 12, "\xe7\xe7\xe7\xf5", 4));
    assert(!memcmp(writes + commands - 12, "\xf5\xf5\xf5\xf5\xf4\xf0\xeb\xe6\xe6\xe6\xf5\xea", 12));
    handler(0x19);
    handler(0xff);
    handler(13);
    assert(dx == -1 && dy == -13 && buttons == 1);
    feed(766, 511, 127, 2, false);
    assert(dx == -2 && dy == 1 && buttons == 2);
    feed(4, 12, 127, 4, false);
    assert(!dx && !dy && wheel == 1);
    feed(128, 32, 40, 0, false);
    feed(130, 42, 40, 0, false);
    assert(dx == 2 && dy == 10 && !buttons);
    puts("ALPS v2: model gates, remote verification, tap, edge scroll, DualPoint and rollback: OK");
}
