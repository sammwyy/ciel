#include <ciel/tty/console.h>
#include <ciel/lib/printf.h>

static const console_backend_t *backend;
static void (*debug_putc)(char);
static bool active;

void console_debug_register(void (*putc)(char))
{
    debug_putc = putc;
}

void console_debug_putc(char c)
{
    if (debug_putc)
        debug_putc(c);
}

void console_debug_write(const char *s)
{
    while (*s)
        console_debug_putc(*s++);
}

void console_register(const console_backend_t *driver)
{
    backend = driver;
}

void console_init(const boot_framebuffer_t *display)
{
    if (backend) {
        backend->init(display);
        active = true;
    }
}

bool console_active(void)
{
    return active;
}

void console_disable(void)
{
    active = false;
}

void console_clear(void)
{
    if (active)
        backend->clear();
}

void console_set_color(uint8_t fg, uint8_t bg)
{
    if (active)
        backend->set_color(fg, bg);
}

void console_putc(char c)
{
    if (active)
        backend->putc(c);
}

void console_write(const char *s)
{
    while (*s)
        console_putc(*s++);
}

void console_printf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    console_write(buf);
}
