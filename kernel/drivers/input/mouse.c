/* PS/2 mouse driver.
 *
 * The auxiliary device is enabled through the 8042 controller and delivers
 * three byte packets on IRQ12.  The driver keeps an absolute cursor
 * position clamped to the screen and queues movement/button events for the
 * window manager.
 */

#include <arch/platform.h>
#include <ciel/device/driver.h>
#include <ciel/device/input.h>
#include <ciel/gfx/graphics.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include "alps.h"
#include "trackpoint.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

#define QUEUE_SIZE 64

static volatile mouse_event_t queue[QUEUE_SIZE];
static volatile uint32_t      q_head, q_tail;

static uint8_t packet[4];
static int     packet_index;
static int     packet_size = 3;
static bool    has_wheel;
static int     cursor_x, cursor_y;
static int     reported_x, reported_y;
static unsigned speed = 2;
static bool     natural_scroll;
static int remainder_x, remainder_y;
static int     bound_w = 1024, bound_h = 768;
static uint8_t buttons;
static uint8_t ps2_buttons, usb_buttons;
static bool    present, auxiliary;
static void (*extension)(uint8_t);
static const char *pad;
static bool trackpoint;

static bool wait_write(void)
{
    for (int i = 0; i < 100000; i++)
        if ((inb(PS2_STATUS) & 0x02) == 0)
            return true;
    return false;
}

static bool wait_read(void)
{
    for (int i = 0; i < 100000; i++)
        if (inb(PS2_STATUS) & 0x01)
            return true;
    return false;
}

static bool ctrl_command(uint8_t cmd)
{
    if (!wait_write())
        return false;
    outb(PS2_CMD, cmd);
    return true;
}

static int aux_read(void)
{
    for (unsigned i = 0; i < 100000; i++) {
        unsigned status = inb(PS2_STATUS);
        if (status & 1)
            return (status & 0xe0) == 0x20 ? inb(PS2_DATA) : -1;
    }
    return -1;
}

static bool mouse_command(uint8_t cmd)
{
    if (!ctrl_command(0xD4) || !wait_write())
        return false;
    outb(PS2_DATA, cmd);
    return aux_read() == 0xFA;
}

static bool mouse_set_rate(uint8_t rate)
{
    return mouse_command(0xF3) && mouse_command(rate);
}

static int mouse_get_id(void)
{
    return mouse_command(0xF2) ? aux_read() : -1;
}

static void push_event(const mouse_event_t *ev)
{
    if (q_head != q_tail && !ev->pressed && !ev->released && !ev->wheel) {
        uint32_t prev = (q_head + QUEUE_SIZE - 1) % QUEUE_SIZE;
        volatile mouse_event_t *last = &queue[prev];
        if (!last->pressed && !last->released && !last->wheel &&
            last->buttons == ev->buttons) {
            last->x = ev->x;
            last->y = ev->y;
            last->dx += ev->dx;
            last->dy += ev->dy;
            last->moved = last->moved || ev->moved;
            display_dev_wake();
            return;
        }
    }
    uint32_t next = (q_head + 1) % QUEUE_SIZE;
    if (next == q_tail)
        return;
    queue[q_head] = *ev;
    q_head        = next;
    display_dev_wake();
}

static void motion(int dx, int dy, int wheel);

static void mouse_isr(regs_t *regs)
{
    UNUSED(regs);

    for (unsigned limit = 0; limit < 16; limit++) {
        uint8_t status = inb(PS2_STATUS);
        if (!(status & 0x01) || !(status & 0x20))
            return; /* not mouse data */

        uint8_t byte = inb(PS2_DATA);
        if (extension) {
            extension(byte);
            continue;
        }

        /* Bit 3 of the first byte is always set; use it to resynchronise. */
        if (packet_index == 0 && !(byte & 0x08))
            continue;

        packet[packet_index++] = byte;
        if (packet_index < packet_size)
            continue;
        packet_index = 0;

        uint8_t flags = packet[0];
        if (flags & 0xC0)
            continue; /* X or Y overflow: discard the packet */

        int dx = (int)packet[1];
        int dy = (int)packet[2];
        if (flags & 0x10)
            dx -= 256;
        if (flags & 0x20)
            dy -= 256;

        /* Wheel mice (IntelliMouse extension) put a signed notch count, two's
         * complement, in the 4th byte. */
        int wheel = has_wheel ? (int)(int8_t)packet[3] : 0;

        ps2_buttons = flags & 7;
        dy = -dy;
        if (trackpoint) {
            static int remainder;
            wheel = trackpoint_scroll(&remainder, &dx, &dy, ps2_buttons);
        }
        motion(dx, dy, wheel);
    }
}

void mouse_hid_report(int dx, int dy, int wheel, uint8_t state)
{
    bool saved = irq_save();
    present = true;
    usb_buttons = state & 7;
    motion(dx, dy, wheel);
    irq_restore(saved);
}

unsigned mouse_speed(void) { return speed; }

void mouse_set_speed(unsigned value)
{
    bool saved = irq_save();
    speed = CLAMP(value, 1u, 4u);
    remainder_x = remainder_y = 0;
    irq_restore(saved);
}

void mouse_set_natural_scroll(bool enabled)
{
    natural_scroll = enabled;
}

static void position(int x, int y, int wheel)
{
    int old_x = cursor_x, old_y = cursor_y;
    cursor_x = CLAMP(x, 0, bound_w - 1);
    cursor_y = CLAMP(y, 0, bound_h - 1);

    uint8_t new_buttons = ps2_buttons | usb_buttons;
    mouse_event_t ev    = {
        .x        = cursor_x,
        .y        = cursor_y,
        .dx       = cursor_x - old_x,
        .dy       = cursor_y - old_y,
        .wheel    = natural_scroll ? -wheel : wheel,
        .buttons  = new_buttons,
        .pressed  = (uint8_t)(new_buttons & ~buttons),
        .released = (uint8_t)(buttons & ~new_buttons),
        .moved    = (cursor_x != old_x || cursor_y != old_y),
    };
    buttons = new_buttons;

    if (ev.moved || ev.pressed || ev.released || ev.wheel)
        push_event(&ev);
}

static void motion(int dx, int dy, int wheel)
{
    /* Retain subpixel motion at half speed for precise positioning. */
    remainder_x += dx * (int)speed;
    remainder_y += dy * (int)speed;
    position(cursor_x + remainder_x / 2, cursor_y + remainder_y / 2, wheel);
    remainder_x %= 2;
    remainder_y %= 2;
}

void mouse_tablet_report(unsigned x, unsigned y, int wheel, uint8_t state)
{
    if (x > 32767 || y > 32767)
        return;
    bool saved = irq_save();
    present = true;
    usb_buttons = state & 7;
    /* Absolute coordinates already incorporate the host's pointer speed. */
    position((x * (bound_w - 1) + 16383) / 32767,
             (y * (bound_h - 1) + 16383) / 32767, wheel);
    irq_restore(saved);
}

static void identify_pointer(void)
{
    /* Synaptics query 00 is a standard resolution/status sequence on
     * ordinary mice. The distinguishing byte cannot be a resolution. */
    for (unsigned i = 0; i < 4; i++)
        if (!mouse_command(0xe8) || !mouse_command(0))
            return;
    if (!mouse_command(0xe9))
        return;
    int minor = aux_read(), signature = aux_read(), version = aux_read();
    if (minor < 0 || version < 0)
        return;
#ifndef CIEL_NO_MODULES
    if (signature == 0x47 && (version & 15) >= 4)
        pad = "ps2:synaptics";
    else if (!signature && mouse_command(0xf6) && alps_identify(mouse_command, aux_read))
        pad = "ps2:alps";
#endif
    if (!pad && !signature && trackpoint_identify(mouse_command, aux_read)) {
        trackpoint = true;
        klog("[mous] IBM TrackPoint middle-button scrolling\n");
    }
}

static bool install(bool (*configure)(void), void (*decode)(uint8_t))
{
    bool saved = irq_save();
    if (extension || !configure || !decode || !pad || (inb(PS2_STATUS) & 1)) {
        irq_restore(saved);
        return false;
    }
    packet_index = 0;
    bool ok = mouse_command(0xf5) && configure() && mouse_command(0xf4);
    if (ok)
        extension = decode;
    else {
        /* A failed remote poll may still have packet bytes before the
         * next ACK. Never read a pending keyboard byte as auxiliary data. */
        for (unsigned i = 0; i < 6 && (inb(PS2_STATUS) & 0x21) == 0x21; i++)
            (void)inb(PS2_DATA);
        if (!mouse_command(0xf6) || !mouse_command(0xf4))
            klog("[mous] failed to restore relative reporting\n");
    }
    irq_restore(saved);
    return ok;
}

static void aux_report(int dx, int dy, int wheel, uint8_t state)
{
    ps2_buttons = state & 7;
    motion(dx, dy, wheel);
}

static bool mouse_setup(void)
{
    /* Drain anything stale before talking to the controller. */
    for (int i = 0; i < 32 && (inb(PS2_STATUS) & 0x01); i++)
        (void)inb(PS2_DATA);

    /* Turn on IRQ12 in the controller configuration byte. */
    if (!ctrl_command(0xA8) || !ctrl_command(0x20) || !wait_read()) {
        klog("[mous] controller did not return its configuration byte\n");
        return false;
    }
    uint8_t config = inb(PS2_DATA);
    config |= 0x02;           /* auxiliary interrupt enable */
    config &= (uint8_t)~0x20; /* auxiliary clock enable     */
    if (!ctrl_command(0x60) || !wait_write()) {
        klog("[mous] controller would not accept a new configuration\n");
        return false;
    }
    outb(PS2_DATA, config);

    if (!mouse_command(0xF6)) { /* restore defaults */
        klog("[mous] device did not acknowledge 'set defaults'\n");
        return false;
    }

    /* IntelliMouse wheel handshake: three specific sample-rate writes
     * followed by "get device ID" switches a wheel mouse into 4-byte packet
     * mode and makes it report an ID of 3. Data reporting is still off at
     * this point (a fresh 0xF6 reset leaves it disabled), so this is safe. */
    if (mouse_set_rate(200) && mouse_set_rate(100) && mouse_set_rate(80) &&
        mouse_get_id() == 3) {
        has_wheel   = true;
        packet_size = 4;
        klog("[mous] wheel extension enabled\n");
    } else {
        identify_pointer();
        if (!mouse_command(0xf6))
            return false;
    }

    /* 100 Hz stays well above 60 Hz display refresh while halving IRQ12 bursts. */
    mouse_set_rate(100);
    if (!mouse_command(0xF4)) { /* enable data reporting */
        klog("[mous] device did not acknowledge 'enable reporting'\n");
        return false;
    }
    return true;
}

static void mouse_init(void)
{
    q_head = q_tail = 0;
    packet_index    = 0;
    packet_size     = 3;
    has_wheel       = false;
    buttons         = 0;
    reported_x = cursor_x = bound_w / 2;
    reported_y = cursor_y = bound_h / 2;

    /* The 8042 delivers command responses through the same output buffer the
     * keyboard uses, so the keyboard interrupt handler must not be allowed to
     * steal them while we are configuring the auxiliary device. */
    pic_mask_irq(1);
    bool saved = irq_save();

    bool ok = mouse_setup();

    irq_restore(saved);
    pic_unmask_irq(1);

    if (!ok)
        return;

    auxiliary = present = true;
    if (pad) {
        static ps2_aux_t aux = {mouse_command, aux_read, install, aux_report};
        device_register(pad, DEVICE_BUS_PS2, &aux);
    }
    irq_install(12, mouse_isr);
}
INITCALL(INIT_LEGACY, mouse_init);

bool mouse_ps2_present(void)
{
    return auxiliary;
}

bool mouse_present(void)
{
    return present;
}

void mouse_set_bounds(int width, int height)
{
    bool saved = irq_save();
    bound_w  = width;
    bound_h  = height;
    reported_x = cursor_x = CLAMP(cursor_x, 0, bound_w - 1);
    reported_y = cursor_y = CLAMP(cursor_y, 0, bound_h - 1);
    irq_restore(saved);
}

bool mouse_pending(void)
{
    return q_tail != q_head;
}

bool mouse_poll(mouse_event_t *out)
{
    bool saved = irq_save();
    bool got   = false;
    if (q_tail != q_head) {
        *out   = queue[q_tail];
        q_tail = (q_tail + 1) % QUEUE_SIZE;
        reported_x = out->x;
        reported_y = out->y;
        got    = true;
    }
    irq_restore(saved);
    return got;
}

void mouse_get_position(int *x, int *y)
{
    /* An interrupt during composition belongs to the next window move. */
    *x = reported_x;
    *y = reported_y;
}

uint8_t mouse_buttons(void)
{
    return buttons;
}
