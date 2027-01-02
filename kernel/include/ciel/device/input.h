/* Keyboard and mouse input. */
#ifndef CIEL_INPUT_H
#define CIEL_INPUT_H

#include <ciel/types.h>

/* Non-printable keys use codes above the ASCII range. */
enum {
    KEY_NONE      = 0,
    KEY_BACKSPACE = 8,
    KEY_TAB       = 9,
    KEY_ENTER     = 10,
    KEY_ESCAPE    = 27,

    KEY_UP = 0x100,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_HOME,
    KEY_END,
    KEY_PAGEUP,
    KEY_PAGEDOWN,
    KEY_INSERT,
    KEY_DELETE,
    KEY_SUPER,
    KEY_F1,
    KEY_F2,
    KEY_F3,
    KEY_F4,
    KEY_F5,
    KEY_F6,
    KEY_F7,
    KEY_F8,
    KEY_F9,
    KEY_F10,
    KEY_F11,
    KEY_F12,
    KEY_PRINTSCREEN,
    KEY_VOL_MUTE,
    KEY_VOL_DOWN,
    KEY_VOL_UP,
    KEY_SHIFT,
    KEY_CTRL,
    KEY_ALT,
};

#define KMOD_SHIFT 0x01
#define KMOD_CTRL  0x02
#define KMOD_ALT   0x04
#define KMOD_CAPS  0x08
#define KMOD_SUPER 0x10

typedef struct {
    uint16_t code; /* KEY_* or the ASCII code of a printable key */
    char     ch;   /* printable character, or 0                  */
    uint8_t  mods;
    uint16_t scan, generation; /* internal identity of this physical press */
} key_event_t;

#define MOUSE_LEFT   0x01
#define MOUSE_RIGHT  0x02
#define MOUSE_MIDDLE 0x04

typedef struct {
    int     x, y;
    int     dx, dy;
    int     wheel;    /* vertical scroll notches, positive = away from user */
    uint8_t buttons;  /* currently held    */
    uint8_t pressed;  /* newly pressed     */
    uint8_t released; /* newly released    */
    bool    moved;
} mouse_event_t;

void keyboard_hid_key(uint8_t usage, uint8_t modifiers, bool released);
bool keyboard_held(uint16_t scan, uint16_t generation);
typedef enum { KEYBOARD_LAYOUT_US, KEYBOARD_LAYOUT_ES } keyboard_layout_t;
void keyboard_set_layout(keyboard_layout_t layout);
keyboard_layout_t keyboard_get_layout(void);
void keyboard_set_fast_repeat(bool fast);
bool keyboard_poll(key_event_t *out);
bool keyboard_pending(void);
uint8_t keyboard_mods(void);

bool mouse_present(void);
bool mouse_ps2_present(void);
/* The i8042 driver owns command serialization and the relative fallback.
 * Only retain the IRQ decoder after the extension has been verified. */
typedef struct {
    bool (*command)(uint8_t byte);
    int (*read)(void);
    bool (*install)(bool (*configure)(void), void (*decode)(uint8_t));
    void (*report)(int dx, int dy, int wheel, uint8_t buttons);
} ps2_aux_t;
void mouse_hid_report(int dx, int dy, int wheel, uint8_t buttons);
void mouse_tablet_report(unsigned x, unsigned y, int wheel, uint8_t buttons);
bool mouse_poll(mouse_event_t *out);
bool mouse_pending(void);
void mouse_get_position(int *x, int *y);
uint8_t mouse_buttons(void);
void mouse_set_bounds(int width, int height);
unsigned mouse_speed(void);
void mouse_set_speed(unsigned speed);
void mouse_set_natural_scroll(bool enabled);

#endif /* CIEL_INPUT_H */
