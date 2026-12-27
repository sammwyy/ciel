/* Fatal error reporting.
 *
 * A panic must be visible no matter which stage of boot we are in, so the
 * message is written to the serial port, to the VGA text console if we are
 * still in text mode, and painted directly into the framebuffer once the
 * graphics stack is up.
 */

#include <arch/platform.h>
#include <ciel/tty/console.h>
#include <ciel/gfx/graphics.h>
#include <arch/io.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

static bool panicking;

static void draw_graphical_panic(const char *message)
{
    const color_t bg    = RGB(20, 30, 90);
    const color_t fg    = RGB(235, 235, 245);
    const color_t badge = RGB(220, 70, 70);

    gfx_clip_reset();
    gfx_clear(bg);

    int x = 48, y = 48;
    gfx_fill_rect(x, y, 220, 28, badge);
    gfx_text(x + 10, y + 6, "KERNEL PANIC", RGB(255, 255, 255));
    y += 56;

    gfx_text(x, y, CIEL_NAME " " CIEL_VERSION " has stopped to avoid damage.",
             fg);
    y += FONT_H * 2;

    /* Wrap the message on newlines and on the screen width. */
    int         max_cols = (gfx_width() - 2 * x) / FONT_W;
    const char *p        = message;
    while (*p && y < gfx_height() - FONT_H * 3) {
        int len = 0;
        while (p[len] && p[len] != '\n' && len < max_cols)
            len++;
        gfx_text_n(x, y, p, (size_t)len, fg);
        y += FONT_H;
        p += len;
        if (*p == '\n')
            p++;
    }

    y += FONT_H;
    gfx_text(x, y, "The system has been halted. Reset this machine.",
             RGB(180, 190, 220));
    gfx_mark_all_dirty();
    gfx_present();
}

NORETURN void panic(const char *fmt, ...)
{
    char    message[1024];
    va_list ap;

    cli();

    if (panicking) {
        /* A fault inside the panic path: stop immediately. */
        console_debug_write("\n[panic] recursive panic, halting\n");
        arch_halt();
    }
    panicking = true;

    va_start(ap, fmt);
    kvsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);

    console_debug_write("\n*** KERNEL PANIC ***\n");
    console_debug_write(message);
    console_debug_write("\n*** system halted ***\n");

    if (gfx_active()) {
        draw_graphical_panic(message);
    } else if (console_active()) {
        console_set_color(CONSOLE_WHITE, CONSOLE_RED);
        console_clear();
        console_write("*** KERNEL PANIC ***\n\n");
        console_write(message);
        console_write("\n\nThe system has been halted.");
    }

    arch_halt();
}
