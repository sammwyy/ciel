/* Boot and recovery console. Firmware graphics mode has no VGA text plane. */

#include <ciel/tty/console.h>
#include <ciel/device/driver.h>
#include <ciel/gfx/graphics.h>
#include <arch/io.h>
#include <ciel/lib/string.h>

#define VGA_MEM    ((volatile uint16_t *)0xB8000)
#define VGA_COLS   80
#define VGA_ROWS   25
#define CRTC_INDEX 0x3D4
#define CRTC_DATA  0x3D5

static uint8_t attr   = (CONSOLE_BLACK << 4) | CONSOLE_LGRAY;
static int     cursor_x;
static int     cursor_y;
static const boot_framebuffer_t *display;

static void *scanline(unsigned y)
{
    return (void *)((uintptr_t)display->address + y * display->pitch);
}

static void put_cell(int x, int y, uint8_t c)
{
    if (!display) {
        VGA_MEM[y * VGA_COLS + x] = (uint16_t)(c | (attr << 8));
        return;
    }
    static const uint32_t colors[] = {
        0x000000, 0x0000aa, 0x00aa00, 0x00aaaa, 0xaa0000, 0xaa00aa, 0xaa5500, 0xaaaaaa,
        0x555555, 0x5555ff, 0x55ff55, 0x55ffff, 0xff5555, 0xff55ff, 0xffff55, 0xffffff
    };
    for (int row = 0; row < FONT_H; row++) {
        void *dst = scanline(y * FONT_H + row);
        for (int col = 0; col < FONT_W; col++) {
            color_t color = colors[(font8x16[c][row] & (0x80 >> col)) ? (attr & 15) : (attr >> 4)];
            if (display->bpp == 16)
                ((uint16_t *)dst)[x * FONT_W + col] = rgb565(color);
            else
                ((uint32_t *)dst)[x * FONT_W + col] = color;
        }
    }
}

static void toggle_cursor(void)
{
    void *row = scanline(cursor_y * FONT_H + FONT_H - 1);
    for (unsigned i = 0; i < FONT_W; i++) {
        if (display->bpp == 16)
            ((uint16_t *)row)[cursor_x * FONT_W + i] ^= 0xffff;
        else
            ((uint32_t *)row)[cursor_x * FONT_W + i] ^= 0xffffff;
    }
}

static void move_cursor(void)
{
    if (display) {
        toggle_cursor();
        return;
    }
    uint16_t pos = (uint16_t)(cursor_y * VGA_COLS + cursor_x);
    outb(CRTC_INDEX, 0x0F);
    outb(CRTC_DATA, (uint8_t)(pos & 0xFF));
    outb(CRTC_INDEX, 0x0E);
    outb(CRTC_DATA, (uint8_t)((pos >> 8) & 0xFF));
}

static void vga_text_set_color(uint8_t fg, uint8_t bg);
static void vga_text_clear(void);

static void vga_text_init(const boot_framebuffer_t *mode)
{
    display = mode;
    vga_text_set_color(CONSOLE_LGRAY, CONSOLE_BLACK);
    vga_text_clear();
    if (display)
        return;

    /* Enable a visible underline cursor (scanlines 13-14). */
    outb(CRTC_INDEX, 0x0A);
    outb(CRTC_DATA, 13);
    outb(CRTC_INDEX, 0x0B);
    outb(CRTC_DATA, 14);
}

static void vga_text_set_color(uint8_t fg, uint8_t bg)
{
    attr = (uint8_t)((bg << 4) | (fg & 0x0F));
}

static void vga_text_clear(void)
{
    for (int y = 0; y < VGA_ROWS; y++)
        for (int x = 0; x < VGA_COLS; x++)
            put_cell(x, y, ' ');
    cursor_x = cursor_y = 0;
    move_cursor();
}

static void scroll(void)
{
    if (display) {
        for (int y = FONT_H; y < VGA_ROWS * FONT_H; y++)
            memcpy(scanline(y - FONT_H), scanline(y), VGA_COLS * FONT_W * (display->bpp / 8));
    } else {
        for (int y = 1; y < VGA_ROWS; y++)
            for (int x = 0; x < VGA_COLS; x++)
                VGA_MEM[(y - 1) * VGA_COLS + x] = VGA_MEM[y * VGA_COLS + x];
    }
    for (int x = 0; x < VGA_COLS; x++)
        put_cell(x, VGA_ROWS - 1, ' ');
    cursor_y = VGA_ROWS - 1;
}

static void vga_text_putc(char c)
{
    static unsigned escape, value;
    if (c == 27) {
        escape = 1;
        value = 0;
        return;
    }
    if (escape) {
        if (escape == 1 && c == '[') {
            escape = 2;
            return;
        }
        if (escape == 2 && c >= '0' && c <= '9') {
            value = value * 10 + c - '0';
            return;
        }
        if (escape == 2 && c == 'J' && value == 2)
            vga_text_clear();
        if (escape == 2 && c == 'D') {
            if (display)
                toggle_cursor();
            if (cursor_x)
                cursor_x--;
            else if (cursor_y) {
                cursor_x = VGA_COLS - 1;
                cursor_y--;
            }
            move_cursor();
        }
        escape = 0;
        return;
    }

    if ((uint8_t)c < 0x20 && c != '\n' && c != '\t' && c != '\b' && c != '\r')
        return;
    if (display)
        toggle_cursor();
    switch (c) {
    case '\n':
        cursor_x = 0;
        cursor_y++;
        break;
    case '\r':
        cursor_x = 0;
        break;
    case '\t':
        cursor_x = (cursor_x + 8) & ~7;
        break;
    case '\b':
        if (cursor_x > 0)
            cursor_x--;
        else if (cursor_y) {
            cursor_x = VGA_COLS - 1;
            cursor_y--;
        }
        put_cell(cursor_x, cursor_y, ' ');
        break;
    default:
        put_cell(cursor_x, cursor_y, (uint8_t)c);
        cursor_x++;
        break;
    }

    if (cursor_x >= VGA_COLS) {
        cursor_x = 0;
        cursor_y++;
    }
    while (cursor_y >= VGA_ROWS)
        scroll();
    move_cursor();
}

static void register_text_console(void)
{
    static const console_backend_t backend = {
        .init = vga_text_init, .clear = vga_text_clear,
        .set_color = vga_text_set_color, .putc = vga_text_putc
    };
    console_register(&backend);
}
INITCALL(INIT_EARLY, register_text_console);
