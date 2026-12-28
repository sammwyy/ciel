/* Boot and recovery console. Firmware graphics mode has no VGA text plane. */

#include <ciel/tty/console.h>
#include <ciel/device/driver.h>
#include <ciel/gfx/graphics.h>
#include <arch/io.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/text.h>
#include <ciel/vt.h>

#define VGA_MEM    ((volatile uint16_t *)0xB8000)
#define VGA_COLS   80
#define VGA_ROWS   25
#define CRTC_INDEX 0x3D4
#define CRTC_DATA  0x3D5

static uint8_t attr   = (CONSOLE_BLACK << 4) | CONSOLE_LGRAY;
static int     cursor_x;
static int     cursor_y;
static const boot_framebuffer_t *display;
static ciel_utf8_stream_t stream;
static ciel_vt_t vt = CIEL_VT_INIT;
static uint16_t *shadow, *saved_cells;
static ciel_vt_t primary;
static uint8_t saved_attr;

/* Firmware graphics has no readable character plane. Track cells, not a
 * second framebuffer, once the early boot allocator has been replaced. */
static void track_cells(void)
{
    if (display)
        shadow = kcalloc(VGA_COLS * VGA_ROWS, sizeof(*shadow));
}
INITCALL(INIT_INPUT, track_cells);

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
    if (shadow)
        shadow[y * VGA_COLS + x] = c | (attr << 8);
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
    if (vt.hidden)
        return;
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
    if (saved_cells) {
        kfree(saved_cells);
        saved_cells = NULL;
    }
    stream.used = 0;
    vt = (ciel_vt_t)CIEL_VT_INIT;
    if (!display) {
        outb(CRTC_INDEX, 0x0A);
        outb(CRTC_DATA, 13);
    }
    for (int y = 0; y < VGA_ROWS; y++)
        for (int x = 0; x < VGA_COLS; x++)
            put_cell(x, y, ' ');
    cursor_x = cursor_y = 0;
    move_cursor();
}

static void shift_rows(int first, int end, int count)
{
    for (int i = 0; i < end - first; i++) {
        int dst = count > 0 ? first + i : end - 1 - i;
        int src = dst + count;
        if (src < first || src >= end) {
            for (int x = 0; x < VGA_COLS; x++)
                put_cell(x, dst, ' ');
        } else if (display) {
            for (int j = 0; j < FONT_H; j++)
                memcpy(scanline(dst * FONT_H + j), scanline(src * FONT_H + j),
                       VGA_COLS * FONT_W * (display->bpp / 8));
            if (shadow)
                memcpy(shadow + dst * VGA_COLS, shadow + src * VGA_COLS, VGA_COLS * sizeof(*shadow));
        } else {
            for (int x = 0; x < VGA_COLS; x++)
                VGA_MEM[dst * VGA_COLS + x] = VGA_MEM[src * VGA_COLS + x];
        }
    }
}

static void switch_screen(bool enter)
{
    if (enter) {
        if (display && !shadow)
            return;
        saved_cells = kmalloc(VGA_COLS * VGA_ROWS * sizeof(*saved_cells));
        if (!saved_cells)
            return;
        primary = vt;
        primary.x = cursor_x;
        primary.y = cursor_y;
        saved_attr = attr;
        vt = (ciel_vt_t){.fg = 7, .alternate = 1};
        cursor_x = cursor_y = 0;
        attr = 7;
        for (int i = 0; i < VGA_COLS * VGA_ROWS; i++) {
            saved_cells[i] = display ? shadow[i] : VGA_MEM[i];
            put_cell(i % VGA_COLS, i / VGA_COLS, ' ');
        }
    } else if (saved_cells) {
        vt = primary;
        cursor_x = primary.x;
        cursor_y = primary.y;
        for (int i = 0; i < VGA_COLS * VGA_ROWS; i++) {
            attr = saved_cells[i] >> 8;
            put_cell(i % VGA_COLS, i / VGA_COLS, saved_cells[i]);
        }
        attr = saved_attr;
        kfree(saved_cells);
        saved_cells = NULL;
    }
}

static unsigned vga_color(unsigned ansi)
{
    /* ANSI and VGA order red and blue in opposite bit positions. */
    return (ansi & 10) | ((ansi & 1) << 2) | ((ansi & 4) >> 2);
}

static void emit_cell(char c)
{
    bool visible = !vt.hidden;
    int action = ciel_vt_feed(&vt, c, VGA_COLS, VGA_ROWS, cursor_x, cursor_y);
    if (action == CIEL_VT_SKIP)
        return;
    if (action == CIEL_VT_STYLE) {
        unsigned color = ciel_vt_color(&vt);
        vga_text_set_color(vga_color(color), vga_color(color >> 4));
        return;
    }
    if (action != CIEL_VT_TEXT) {
        if (display && visible)
            toggle_cursor();
        if (action == CIEL_VT_ENTER || action == CIEL_VT_LEAVE)
            switch_screen(action == CIEL_VT_ENTER);
        if (!display && (action == CIEL_VT_CURSOR || action == CIEL_VT_ENTER || action == CIEL_VT_LEAVE)) {
            outb(CRTC_INDEX, 0x0A);
            outb(CRTC_DATA, vt.hidden ? 0x20 : 13);
        } else if (action == CIEL_VT_MOVE || action == CIEL_VT_SCROLL) {
            if (action == CIEL_VT_SCROLL)
                shift_rows(vt.first, vt.end, vt.scroll);
            cursor_x = vt.x;
            cursor_y = vt.y;
        } else if (action == CIEL_VT_ERASE) {
            for (unsigned i = vt.first; i < vt.end; i++)
                put_cell(i % VGA_COLS, i / VGA_COLS, ' ');
        }
        move_cursor();
        return;
    }

    if ((uint8_t)c < 0x20 && c != '\n' && c != '\t' && c != '\b' && c != '\r')
        return;
    if (display && visible)
        toggle_cursor();
    switch (c) {
    case '\n':
        cursor_x = 0;
        if (cursor_y + 1 == (vt.lower ? (int)vt.lower : VGA_ROWS))
            shift_rows(vt.upper, cursor_y + 1, 1);
        else if (cursor_y < VGA_ROWS - 1)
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
        if (cursor_y + 1 == (vt.lower ? (int)vt.lower : VGA_ROWS))
            shift_rows(vt.upper, cursor_y + 1, 1);
        else if (cursor_y < VGA_ROWS - 1)
            cursor_y++;
    }
    move_cursor();
}

static void vga_text_putc(char c)
{
    /* The framebuffer uses Latin-1; a hardware text plane uses CP437. */
    static const uint8_t cp437[96] = {
        255, 173, 155, 156, 63, 157, 63, 63, 63, 63, 166, 174, 170, 63, 63, 63,
        248, 241, 253, 63, 63, 230, 63, 250, 63, 63, 167, 175, 172, 171, 63, 168,
        63, 63, 63, 63, 142, 143, 146, 128, 63, 144, 63, 63, 63, 63, 63, 63,
        63, 165, 63, 63, 63, 63, 153, 63, 63, 63, 63, 63, 154, 63, 63, 225,
        133, 160, 131, 63, 132, 134, 145, 135, 138, 130, 136, 137, 141, 161, 140, 139,
        63, 164, 149, 162, 147, 63, 148, 246, 63, 151, 163, 150, 129, 63, 63, 152
    };
    uint32_t cells[2];
    unsigned n = ciel_utf8_feed(&stream, (uint8_t)c, cells);
    for (unsigned i = 0; i < n; i++) {
        unsigned ch = cells[i];
        if (ch > 255 || (ch >= 128 && ch < 160))
            ch = '?';
        emit_cell(!display && ch >= 160 ? cp437[ch - 160] : ch);
    }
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
