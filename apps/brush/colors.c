#include "brush.h"
#include <stdio.h>
#include <string.h>

static const uint32_t palettes[][32] = {
    {0x151627, 0x51505f, 0x8d3045, 0xe53246, 0xf96a24, 0xfcb517, 0xf8e434, 0x87c63c,
     0x19945e, 0x008e94, 0x16acde, 0x1864d4, 0x303396, 0x7335af, 0xc2319a, 0x84482e,
     0xffffff, 0xc6cbd6, 0xe49386, 0xff9ea2, 0xffb472, 0xffd875, 0xfff7ad, 0xd5ee8a,
     0x82e5a0, 0x72dfce, 0x83e1ff, 0x8abaef, 0x9c9dde, 0xd3a6ff, 0xffa4dc, 0xe5bc90},
    {0x231c39, 0x433359, 0x673c66, 0x873b62, 0xb64759, 0xde5949, 0xf57c47, 0xffab50,
     0xefa83b, 0xae9341, 0x568057, 0x2a7774, 0x1c526c, 0x2c4076, 0x39305c, 0x664c41,
     0xfff5d4, 0xe1d3b5, 0xcf9c97, 0xfaa5b0, 0xff8e88, 0xffab85, 0xffcf9c, 0xffedac,
     0xffde71, 0xd7cc6a, 0xa8cb72, 0x80d4ae, 0x76cfd5, 0x76a6d7, 0xb3a2ce, 0xcd9465},
    {0x09162b, 0x163759, 0x22507f, 0x1369a8, 0x0092c8, 0x00b3ba, 0x0b9995, 0x006d68,
     0x25483e, 0x43764f, 0x799d4c, 0xe7b63f, 0xdf6c53, 0xbc476f, 0x864892, 0x544c97,
     0xf4feff, 0xc7dce7, 0xabc2dc, 0x7fb4ed, 0x7ad5f9, 0x88efee, 0x80e5c5, 0x6bb9ac,
     0x9dc9b7, 0xb1d8a2, 0xe2f3a1, 0xffe49a, 0xffb298, 0xf7afc7, 0xe1b0e7, 0xafa9ec}};
static const char *const names[] = {"Classic", "Sunset", "Lagoon"};
static struct {
    unsigned palette, used;
    uint32_t colors[CUSTOM];
} swatches;
static int hue, sat, val, control;
static uint32_t mix;
static char hex[10];
static ciel_input_edit_t hex_edit;
static bool valid;

uint32_t checker(int x, int y, int step)
{
    return ((x / step + y / step) & 1) ? 0xffb9c3d1 : 0xfff8fbff;
}

static int palette_fd(char *path)
{
    if (ciel_path(CIEL_APP_CONFIG, "swatches", path, CIEL_PATH_MAX))
        return CIEL_ERR_IO;
    return ciel_open(path);
}

void load_palette(void)
{
    char path[CIEL_PATH_MAX];
    int fd = palette_fd(path);
    if (fd < 0)
        return;
    if (ciel_read(fd, &swatches, sizeof(swatches)) != sizeof(swatches) || swatches.palette >= 3 ||
        swatches.used >= (1u << CUSTOM))
        memset(&swatches, 0, sizeof(swatches));
    ciel_close(fd);
}

static void save_palette(void)
{
    char path[CIEL_PATH_MAX];
    int fd = palette_fd(path);
    if ((fd < 0 && fd != CIEL_ERR_NOT_FOUND) ||
        ciel_replace_file(path, fd < 0 ? -1 : fd, &swatches, sizeof(swatches)))
        app.message = "Palette could not be saved";
    if (fd >= 0)
        ciel_close(fd);
}

void next_palette(void)
{
    swatches.palette = (swatches.palette + 1) % 3;
    app.message = names[swatches.palette];
    save_palette();
}

static void store(int i, uint32_t color)
{
    swatches.used |= 1u << i;
    swatches.colors[i] = color;
    app.message = "Custom color saved";
    save_palette();
}

static uint32_t hsv(int h, int s, int v)
{
    int base = v * (255 - s) / 255, slope = (v - base) * (h % 60) / 60;
    int up = base + slope, down = v - slope;
    const int channels[6][3] = {{v, up, base},   {down, v, base}, {base, v, up},
                                {base, down, v}, {up, base, v},   {v, base, down}};
    const int *p = channels[h / 60];
    return (p[0] << 16) | (p[1] << 8) | p[2];
}

static void sync_hsv(void)
{
    int r = mix >> 16 & 255, g = mix >> 8 & 255, b = mix & 255;
    val = max(r, max(g, b));
    int range = val - min(r, min(g, b));
    sat = val ? (range * 255 + val / 2) / val : 0;
    if (range) {
        hue = r == val   ? (g - b) * 60 / range
              : g == val ? 120 + (b - r) * 60 / range
                         : 240 + (r - g) * 60 / range;
        if (hue < 0)
            hue += 360;
    }
}

static void sample(ciel_canvas_t *c, int x, int y, int w, int h, uint32_t color)
{
    ciel_canvas_frame(c, x, y, w, h, c->theme->border);
    if ((color >> 24) == 255)
        ciel_canvas_fill(c, x + 1, y + 1, w - 2, h - 2, color);
    else
        for (int j = max(y + 1, c->ty); j < min(y + h - 1, c->ty + c->height); j++)
            for (int i = max(x + 1, c->tx); i < min(x + w - 1, c->tx + c->width); i++)
                c->tile[(j - c->ty) * c->width + i - c->tx] = over(checker(i - x, j - y, 5), color);
}

static int cell_width(void)
{
    return clamp(((int)app.ui.width - 174) / 22, 6, 28);
}

static int cell_x(int col)
{
    return 86 + cell_width() * col + (col >= 16 ? 10 : 0);
}

void paint_palette(ciel_canvas_t *c)
{
    int y = c->surface_height - FOOT, w = c->surface_width, cw = cell_width();
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_gradient(c, 0, y, w, 54, t->panel_light, t->panel);
    ciel_canvas_fill(c, 0, y, w, 1, t->border);
    sample(c, 22, y + 19, 29, 28, app.bg);
    sample(c, 7, y + 7, 29, 28, app.fg);
    sample(c, 57, y + 8, 22, 37, 0);
    if (!(app.fg >> 24))
        ciel_canvas_frame(c, 55, y + 6, 26, 41, t->accent);
    for (int i = 0; i < 32 + CUSTOM; i++) {
        int col = i < 32 ? i % 16 : 16 + (i - 32) % 6;
        int x = cell_x(col), top = y + 6 + (i < 32 ? i / 16 : (i - 32) / 6) * 21;
        if (i >= 32 && !(swatches.used & (1u << (i - 32)))) {
            ciel_canvas_frame(c, x, top, cw - 2, 19, t->border);
            ciel_canvas_fill(c, x + cw / 2 - 4, top + 9, 7, 1, t->muted);
            ciel_canvas_fill(c, x + cw / 2 - 1, top + 6, 1, 7, t->muted);
        } else {
            uint32_t color =
                i < 32 ? 0xff000000 | palettes[swatches.palette][i] : swatches.colors[i - 32];
            sample(c, x, top, cw - 2, 19, color);
            if (color == app.fg)
                ciel_canvas_frame(c, x - 1, top - 1, cw, 21, t->foreground);
        }
    }
    int x = cell_x(22) + 4;
    ciel_canvas_button(c, x, y + 5, 68, 22, "Edit...", false);
    ciel_canvas_button(c, x, y + 28, 68, 22, names[swatches.palette], false);
}

bool palette_click(int x, int y, bool right)
{
    int dy = y - ((int)app.ui.height - FOOT);
    if (dy < 0 || dy >= 54)
        return false;
    if (x >= cell_x(22) + 4) {
        command(dy < 28 ? COLOR : PALETTE);
        return true;
    }
    if (x < 53) {
        command(right ? COLOR : SWAP);
        return true;
    }
    uint32_t *dest = right ? &app.bg : &app.fg;
    if (x < 83) {
        *dest = 0;
        app.message = "Transparent ink erases pixels";
    } else if (dy >= 6 && dy < 48) {
        int row = (dy - 6) / 21;
        for (int i = 0; i < 22; i++) {
            if (x < cell_x(i) || x >= cell_x(i) + cell_width())
                continue;
            if (i < 16)
                *dest = 0xff000000 | palettes[swatches.palette][row * 16 + i];
            else {
                int index = row * 6 + i - 16;
                if (right || !(swatches.used & (1u << index)))
                    store(index, app.fg);
                else
                    app.fg = swatches.colors[index];
            }
            break;
        }
    }
    return true;
}

static void update_hex(void)
{
    snprintf(hex, sizeof(hex), "#%06X%02X", mix & 0xffffff, mix >> 24);
    ciel_input_begin(&hex_edit, hex, true);
    valid = true;
}

static bool read_hex(void)
{
    const char *p = hex + (hex[0] == '#');
    unsigned n = strlen(p);
    if (n != 6 && n != 8)
        return false;
    uint32_t value = 0;
    for (; *p; p++) {
        int c = *p | 32;
        if (c >= '0' && c <= '9')
            value = value * 16 + c - '0';
        else if (c >= 'a' && c <= 'f')
            value = value * 16 + c - 'a' + 10;
        else
            return false;
    }
    mix = n == 6 ? 0xff000000 | value : (value >> 8) | (value << 24);
    sync_hsv();
    return true;
}

static ciel_box_t hex_box(rect_t b)
{
    return (ciel_box_t){b.x + 109, b.y + 216, 127, 28};
}

void start_mixer(void)
{
    app.modal = MIXER;
    mix = app.fg;
    control = -1;
    sync_hsv();
    update_hex();
}

void accept_mixer(void)
{
    if (valid)
        app.fg = mix;
    else
        app.modal = MIXER;
}

static int shift(int index)
{
    return (int[]){16, 8, 0, 24}[index];
}

void paint_mixer(ciel_canvas_t *c, rect_t b)
{
    int x = b.x + 15, y = b.y + 38;
    const ciel_gui_theme_t *t = c->theme;
    for (int j = max(0, c->ty - y); j < min(160, c->ty + c->height - y); j++) {
        for (int i = max(0, c->tx - x); i < min(190, c->tx + c->width - x); i++)
            c->tile[(y + j - c->ty) * c->width + x + i - c->tx] =
                hsv(hue, i * 255 / 189, 255 - j * 255 / 159);
        ciel_canvas_fill(c, x + 202, y + j, 20, 1, hsv(j * 359 / 159, 255, 255));
    }
    ciel_canvas_frame(c, x - 1, y - 1, 192, 162, t->border);
    ciel_canvas_frame(c, x + 201, y - 1, 22, 162, t->border);
    int px = x + sat * 189 / 255, py = y + 159 - val * 159 / 255;
    ciel_canvas_frame(c, px - 4, py - 4, 9, 9, 0);
    ciel_canvas_frame(c, px - 3, py - 3, 7, 7, 0xffffff);
    ciel_canvas_frame(c, x + 199, y + hue * 159 / 359 - 2, 26, 5, 0x141d2e);
    char label[20];
    for (int i = 0; i < 4; i++) {
        unsigned v = mix >> shift(i) & 255;
        int top = y + 6 + i * 38;
        snprintf(label, sizeof(label), "%c", "RGBA"[i]);
        ciel_canvas_text(c, x + 238, top, 12, label, t->foreground);
        ciel_canvas_slider(c, x + 255, top + 8, 120, v, 255, 10);
        snprintf(label, sizeof(label), "%3u", v);
        ciel_canvas_text(c, x + 383, top, 30, label, t->foreground);
    }
    sample(c, x, y + 176, 82, 32, mix);
    ciel_canvas_input(c, hex_box(b), hex, &hex_edit, control == -1);
    ciel_canvas_text(c, x + 239, y + 152, 177, "A = 0 erases pixels", t->muted);
    ciel_canvas_button(c, x + 234, y + 177, 175, 29, "Add to custom colors", false);
    for (int i = 0; i < CUSTOM; i++) {
        int left = x + i * 34;
        if (swatches.used & (1u << i))
            sample(c, left, y + 220, 31, 22, swatches.colors[i]);
        else
            ciel_canvas_button(c, left, y + 220, 31, 22, "+", false);
    }
    ciel_canvas_text(c, x, y + 265, 166, valid ? "Right-click to store" : "Use #RRGGBB or +AA",
                     valid ? t->muted : t->danger);
}

bool mixer_event(const ciel_gui_event_t *e, rect_t b)
{
    int x = e->x - b.x - 15, y = e->y - b.y - 38;
    if (e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_ENTER) {
        app.modal = NONE;
        accept_mixer();
        return true;
    }
    if (e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_TAB) {
        control = -1;
        ciel_input_begin(&hex_edit, hex, true);
        return true;
    }
    if (ciel_input_event(&hex_edit, hex_box(b), hex, sizeof(hex), e)) {
        control = -1;
        valid = read_hex();
        return true;
    }
    if (e->type != CIEL_GUI_MOUSE)
        return false;
    if (e->code) {
        control = -1;
        if (x >= 0 && x < 190 && y >= 0 && y < 160)
            control = 0;
        else if (x >= 199 && x < 225 && y >= 0 && y < 160)
            control = 1;
        else if (x >= 255 && x < 375 && y >= 0 && y < 152)
            control = 2 + y / 38;
        else if (inside((rect_t){234, 177, 175, 29}, x, y)) {
            if (!valid)
                return true;
            int i = 0;
            while (i < CUSTOM && (swatches.used & (1u << i)))
                i++;
            if (i < CUSTOM)
                store(i, mix);
            else
                app.message = "Right-click a swatch to replace it";
            return true;
        } else if (inside((rect_t){0, 220, 408, 22}, x, y)) {
            int i = x / 34;
            if (e->code & CIEL_GUI_MOUSE_RIGHT || !(swatches.used & (1u << i))) {
                if (valid)
                    store(i, mix);
            } else {
                mix = swatches.colors[i];
                sync_hsv();
                update_hex();
            }
            return true;
        }
    }
    if (control < 0 || !((e->code | e->mods) & CIEL_GUI_MOUSE_LEFT))
        return false;
    if (control >= 2) {
        int bits = shift(control - 2);
        unsigned v = clamp(x - 260, 0, 110) * 255 / 110;
        mix = (mix & ~(255u << bits)) | (v << bits);
        sync_hsv();
    } else {
        if (!control) {
            sat = clamp(x, 0, 189) * 255 / 189;
            val = 255 - clamp(y, 0, 159) * 255 / 159;
        } else
            hue = clamp(y, 0, 159) * 359 / 159;
        mix = (mix & 0xff000000) | hsv(hue, sat, val);
    }
    update_hex();
    return true;
}
