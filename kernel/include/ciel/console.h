/* Early output is available before the allocator or device model exists. */
#ifndef CIEL_CONSOLE_H
#define CIEL_CONSOLE_H

#include <ciel/boot_info.h>
#include <ciel/kernel.h>
#include <ciel/types.h>

/* Standard CGA/EGA palette entries. */
enum {
    CONSOLE_BLACK = 0, CONSOLE_BLUE, CONSOLE_GREEN, CONSOLE_CYAN, CONSOLE_RED, CONSOLE_MAGENTA,
    CONSOLE_BROWN, CONSOLE_LGRAY, CONSOLE_DGRAY, CONSOLE_LBLUE, CONSOLE_LGREEN, CONSOLE_LCYAN,
    CONSOLE_LRED, CONSOLE_LMAGENTA, CONSOLE_YELLOW, CONSOLE_WHITE
};

typedef struct {
    void (*init)(const boot_framebuffer_t *display);
    void (*clear)(void);
    void (*set_color)(uint8_t fg, uint8_t bg);
    void (*putc)(char c);
} console_backend_t;

void console_register(const console_backend_t *driver);
void console_init(const boot_framebuffer_t *display);
void console_clear(void);
void console_set_color(uint8_t fg, uint8_t bg);
void console_putc(char c);
void console_write(const char *s);
void console_printf(const char *fmt, ...) PRINTFLIKE(1, 2);
bool console_active(void);
void console_disable(void);

void console_debug_register(void (*putc)(char));
void console_debug_putc(char c);
void console_debug_write(const char *s);

#endif /* CIEL_CONSOLE_H */
