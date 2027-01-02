/* PS/2 keyboard driver (scancode set 1).
 *
 * The interrupt handler translates make codes into key events and pushes
 * them into a ring buffer that the desktop event loop drains.  Break codes
 * update the physical key state.  The 0xE0 prefix selects the extended
 * table used by the arrow/navigation keys.
 */

#include <ciel/device/input.h>
#include <ciel/gfx/graphics.h>
#include <arch/platform.h>
#include <ciel/core/bus.h>
#include <ciel/device/driver.h>
#include <arch/io.h>
#include <ciel/kernel.h>

#define KBD_DATA   0x60
#define KBD_STATUS 0x64

#define QUEUE_SIZE 64

static volatile key_event_t queue[QUEUE_SIZE];
static volatile uint32_t    q_head, q_tail;
static uint8_t              mods;
static uint8_t              usb_mods;
static bool                 extended;
/* Odd while held. A quick release and second press between desktop ticks
 * must not be mistaken for typematic repeat. USB has a separate namespace. */
static volatile uint16_t generations[512];
static uint16_t current_scan;
static bool                 super_combo; /* a key was pressed while Win was held */
static keyboard_layout_t    layout = KEYBOARD_LAYOUT_US;

/* Unshifted characters for scancode set 1, index = make code. */
static const char keymap[128] = {
    0,    0,   '1', '2', '3', '4', '5', '6',  /* 00-07 */
    '7',  '8', '9', '0', '-', '=', '\b', '\t',/* 08-0F */
    'q',  'w', 'e', 'r', 't', 'y', 'u', 'i',  /* 10-17 */
    'o',  'p', '[', ']', '\n', 0,  'a', 's',  /* 18-1F */
    'd',  'f', 'g', 'h', 'j', 'k', 'l', ';',  /* 20-27 */
    '\'', '`', 0,   '\\', 'z', 'x', 'c', 'v', /* 28-2F */
    'b',  'n', 'm', ',', '.', '/', 0,   '*',  /* 30-37 */
    0,    ' ', 0,   0,   0,   0,   0,   0,    /* 38-3F */
    0,    0,   0,   0,   0,   0,   0,   '7',  /* 40-47 keypad */
    '8',  '9', '-', '4', '5', '6', '+', '1',  /* 48-4F */
    '2',  '3', '0', '.', 0,   0,   0,   0,    /* 50-57 */
};

static const char keymap_shift[128] = {
    0,    0,   '!', '@', '#', '$', '%', '^',
    '&',  '*', '(', ')', '_', '+', '\b', '\t',
    'Q',  'W', 'E', 'R', 'T', 'Y', 'U', 'I',
    'O',  'P', '{', '}', '\n', 0,  'A', 'S',
    'D',  'F', 'G', 'H', 'J', 'K', 'L', ':',
    '"',  '~', 0,   '|', 'Z', 'X', 'C', 'V',
    'B',  'N', 'M', '<', '>', '?', 0,   '*',
    0,    ' ', 0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,   0,   '7',
    '8',  '9', '-', '4', '5', '6', '+', '1',
    '2',  '3', '0', '.', 0,   0,   0,   0,
};

/* Latin Spanish keeps the alphanumeric block unchanged and maps the
 * punctuation positions commonly used by the PS/2 Spanish layout. */
static const char keymap_es[128] = {
    0, 0, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '\'', '?',
    '\b', '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '`', '+',
    '\n', 0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', 'n', '\'', 0, 0, 'c',
    'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '-', 0, '*', 0, ' ', 0, 0,
};
static const char keymap_es_shift[128] = {
    0, 0, '!', '"', '#', '$', '%', '&', '/', '(', ')', '=', '?', '?',
    '\b', '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '^', '*',
    '\n', 0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', 'N', '"', 0, 0, 'C',
    'Z', 'X', 'C', 'V', 'B', 'N', 'M', ';', ':', '_', 0, '*', 0, ' ', 0, 0,
};

void keyboard_set_layout(keyboard_layout_t value)
{
    layout = value;
    bus_publish(&(bus_event_t){ BUS_KEYBOARD_CHANGED, value, 0, 0 });
}
keyboard_layout_t keyboard_get_layout(void) { return layout; }

static bool kbd_wait_in(void)
{
    for (int i = 0; i < 4000; i++)
        if (!(inb(KBD_STATUS) & 0x02))
            return true;
    return false;
}

void keyboard_set_fast_repeat(bool fast)
{
    bool saved = irq_save();
    if (kbd_wait_in()) {
        outb(KBD_DATA, 0xF3);
        if (kbd_wait_in())
            outb(KBD_DATA, fast ? 0x00 : 0x28);
    }
    irq_restore(saved);
}

static void push_event(uint16_t code, char ch)
{
    uint32_t next = (q_head + 1) % QUEUE_SIZE;
    if (next == q_tail)
        return; /* queue full: drop the oldest input rather than block */
    queue[q_head].code = code;
    queue[q_head].ch   = ch;
    queue[q_head].mods = mods | usb_mods;
    queue[q_head].scan = current_scan;
    queue[q_head].generation = generations[current_scan];
    q_head             = next;
    if (((mods | usb_mods) & KMOD_SUPER) && code != KEY_SUPER)
        super_combo = true;
    display_dev_wake();
}

/* A press is delivered. The desktop reports key-up when this scan's
 * generation is no longer the held one. */
static void modifier(uint8_t bit, uint16_t key, bool released)
{
    if (released)
        mods &= (uint8_t)~bit;
    else {
        mods |= bit;
        push_event(key, 0);
    }
}

static uint16_t extended_key(uint8_t code)
{
    switch (code) {
    case 0x48: return KEY_UP;
    case 0x50: return KEY_DOWN;
    case 0x4B: return KEY_LEFT;
    case 0x4D: return KEY_RIGHT;
    case 0x47: return KEY_HOME;
    case 0x4F: return KEY_END;
    case 0x49: return KEY_PAGEUP;
    case 0x51: return KEY_PAGEDOWN;
    case 0x52: return KEY_INSERT;
    case 0x53: return KEY_DELETE;
    case 0x1C: return KEY_ENTER;  /* keypad enter */
    case 0x35: return '/';        /* keypad slash */
    case 0x37: return KEY_PRINTSCREEN;
    case 0x20: return KEY_VOL_MUTE;
    case 0x2E: return KEY_VOL_DOWN;
    case 0x30: return KEY_VOL_UP;
    case 0x5B:
    case 0x5C: return KEY_SUPER;
    default:   return KEY_NONE;
    }
}

static uint16_t function_key(uint8_t code)
{
    if (code >= 0x3B && code <= 0x44)
        return (uint16_t)(KEY_F1 + (code - 0x3B));
    if (code == 0x57)
        return KEY_F11;
    if (code == 0x58)
        return KEY_F12;
    return KEY_NONE;
}

bool keyboard_held(uint16_t scan, uint16_t generation)
{
    return scan < ARRAY_SIZE(generations) && (generation & 1) && generations[scan] == generation;
}

static void decode(uint8_t scancode, bool usb)
{
    if (scancode == 0xE0) {
        extended = true;
        return;
    }

    bool    released = (scancode & 0x80) != 0;
    uint8_t code     = scancode & 0x7F;
    current_scan = code | (extended ? 128 : 0) | (usb ? 256 : 0);
    if ((generations[current_scan] & 1) == released)
        generations[current_scan]++;

    if (extended) {
        extended = false;
        switch (code) {
        case 0x1D: /* right control */
            modifier(KMOD_CTRL, KEY_CTRL, released);
            return;
        case 0x38: /* right alt */
            modifier(KMOD_ALT, KEY_ALT, released);
            return;
        case 0x5B: /* left/right Windows key */
        case 0x5C:
            /* A lone tap is KEY_SUPER (the start menu); held, it is a
             * modifier for Win+<key> shortcuts. */
            if (!released) {
                if (!(mods & KMOD_SUPER))
                    super_combo = false;
                mods |= KMOD_SUPER;
            } else {
                mods &= (uint8_t)~KMOD_SUPER;
                if (!super_combo)
                    push_event(KEY_SUPER, 0);
            }
            return;
        default:
            break;
        }
        if (!released) {
            uint16_t key = extended_key(code);
            if (key != KEY_NONE)
                push_event(key, key == '/' ? '/' : 0);
        }
        return;
    }

    switch (code) {
    case 0x2A: /* left shift  */
    case 0x36: /* right shift */
        modifier(KMOD_SHIFT, KEY_SHIFT, released);
        return;
    case 0x1D: /* left control */
        modifier(KMOD_CTRL, KEY_CTRL, released);
        return;
    case 0x38: /* left alt */
        modifier(KMOD_ALT, KEY_ALT, released);
        return;
    case 0x3A: /* caps lock */
        if (!released)
            mods ^= KMOD_CAPS;
        return;
    default:
        break;
    }

    if (released)
        return;

    uint16_t fkey = function_key(code);
    if (fkey != KEY_NONE) {
        push_event(fkey, 0);
        return;
    }
    if (code == 0x01) {
        push_event(KEY_ESCAPE, 0);
        return;
    }

    const char *normal = layout == KEYBOARD_LAYOUT_ES ? keymap_es : keymap;
    const char *shifted = layout == KEYBOARD_LAYOUT_ES ? keymap_es_shift :
                                                        keymap_shift;
    char ch = ((mods | usb_mods) & KMOD_SHIFT) ? shifted[code] : normal[code];
    if (layout == KEYBOARD_LAYOUT_ES && code >= 0x47)
        ch = keymap[code];
    if (!ch)
        return;

    /* Caps lock inverts the case of letters only. */
    if (mods & KMOD_CAPS) {
        if (ch >= 'a' && ch <= 'z')
            ch = (char)(ch - 32);
        else if (ch >= 'A' && ch <= 'Z')
            ch = (char)(ch + 32);
    }

    switch (ch) {
    case '\b':
        push_event(KEY_BACKSPACE, 0);
        return;
    case '\t':
        push_event(KEY_TAB, 0);
        return;
    case '\n':
        push_event(KEY_ENTER, 0);
        return;
    default:
        push_event((uint16_t)(uint8_t)ch, ch);
        return;
    }
}

static void keyboard_isr(regs_t *regs)
{
    UNUSED(regs);
    decode(inb(KBD_DATA), false);
}

void keyboard_hid_key(uint8_t usage, uint8_t modifiers, bool released)
{
    /* Map physical usages, not characters: both inputs share layout and caps. */
    static const uint8_t codes[] = {
        [4] = 30,48,46,32,18,33,34,35,23,36,37,38,50,49,24,25,16,19,31,20,22,47,17,45,21,44,
        [30] = 2,3,4,5,6,7,8,9,10,11,28,1,14,15,57,12,13,26,27,43,43,39,40,41,51,52,53,58,
        [58] = 59,60,61,62,63,64,65,66,67,68,87,88,0xb7,
        [73] = 0xd2,0xc7,0xc9,0xd3,0xcf,0xd1,0xcd,0xcb,0xd0,0xc8,
        [84] = 0xb5,55,74,78,0x9c,79,80,81,75,76,77,71,72,73,82,83,86,
        [127] = 0xa0,0xb0,0xae
    };
    bool saved = irq_save();
    uint8_t previous = usb_mods;
    usb_mods = ((modifiers & 0x11) ? KMOD_CTRL : 0) |
               ((modifiers & 0x22) ? KMOD_SHIFT : 0) |
               ((modifiers & 0x44) ? KMOD_ALT : 0) |
               ((modifiers & 0x88) ? KMOD_SUPER : 0);
    if ((previous ^ usb_mods) & KMOD_SUPER) {
        if (usb_mods & KMOD_SUPER)
            super_combo = false;
        else if (!super_combo)
            push_event(KEY_SUPER, 0);
    }
    static const struct { uint8_t bit; uint16_t key, scan; } edges[] = {
        {KMOD_SHIFT, KEY_SHIFT, 400}, {KMOD_CTRL, KEY_CTRL, 401}, {KMOD_ALT, KEY_ALT, 402}
    };
    for (unsigned i = 0; i < ARRAY_SIZE(edges); i++) {
        if (!((previous ^ usb_mods) & edges[i].bit))
            continue;
        current_scan = edges[i].scan;
        if ((generations[current_scan] & 1) == !(usb_mods & edges[i].bit))
            generations[current_scan]++;
        if (usb_mods & edges[i].bit)
            push_event(edges[i].key, 0);
    }
    if (usage < ARRAY_SIZE(codes) && codes[usage]) {
        bool pending = extended;
        extended = (codes[usage] & 0x80) != 0;
        decode((codes[usage] & 0x7f) | (released ? 0x80 : 0), true);
        extended = pending;
    }
    irq_restore(saved);
}

static void keyboard_init(void)
{
    q_head = q_tail = 0;
    mods            = 0;
    extended        = false;

    /* Drain anything the firmware left behind. */
    for (int i = 0; i < 32 && (inb(KBD_STATUS) & 0x01); i++)
        (void)inb(KBD_DATA);

    irq_install(1, keyboard_isr);
}
INITCALL(INIT_INPUT, keyboard_init);

bool keyboard_pending(void)
{
    return q_tail != q_head;
}

bool keyboard_poll(key_event_t *out)
{
    bool saved = irq_save();
    bool got   = false;
    if (q_tail != q_head) {
        *out   = queue[q_tail];
        queue[q_tail] = (key_event_t){0};
        q_tail = (q_tail + 1) % QUEUE_SIZE;
        got    = true;
    }
    irq_restore(saved);
    return got;
}

uint8_t keyboard_mods(void)
{
    return mods | usb_mods;
}
