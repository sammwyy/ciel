#include <gameng.h>
#include <ciel/string.h>
#include <string.h>

static inline uint32_t blend_rgb(uint32_t dst, uint32_t src, uint8_t alpha)
{
    uint32_t inv = 255u - alpha;
    uint32_t rb = (((src & 0x00ff00ffu) * alpha + (dst & 0x00ff00ffu) * inv + 0x00800080u) >> 8) & 0x00ff00ffu;
    uint32_t g = (((src & 0x0000ff00u) * alpha + (dst & 0x0000ff00u) * inv + 0x00008000u) >> 8) & 0x0000ff00u;
    return rb | g;
}

void gameng_pixel(gameng_gfx_t *g, int x, int y, uint32_t color)
{
    if (!g || !g->canvas.tile)
        return;
    int px = x - g->canvas.tx, py = y - g->canvas.ty;
    if ((unsigned)px >= (unsigned)g->canvas.width || (unsigned)py >= (unsigned)g->canvas.height)
        return;
    g->canvas.tile[py * g->canvas.width + px] = color & 0x00ffffffu;
}

void gameng_pixel_alpha(gameng_gfx_t *g, int x, int y, uint32_t color, uint8_t alpha)
{
    if (!g || !g->canvas.tile || !alpha)
        return;
    int px = x - g->canvas.tx, py = y - g->canvas.ty;
    if ((unsigned)px >= (unsigned)g->canvas.width || (unsigned)py >= (unsigned)g->canvas.height)
        return;
    uint32_t *dst = &g->canvas.tile[py * g->canvas.width + px];
    *dst = alpha == 255 ? (color & 0x00ffffffu) : blend_rgb(*dst, color, alpha);
}

void gameng_fill(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color)
{
    if (!g || !g->canvas.tile || w <= 0 || h <= 0)
        return;
    int tx = g->canvas.tx, ty = g->canvas.ty;
    int tw = g->canvas.width, th = g->canvas.height;
    int left = gameng_max(x, tx), top = gameng_max(y, ty);
    int right = gameng_min(x + w, tx + tw), bottom = gameng_min(y + h, ty + th);
    if (right <= left || bottom <= top)
        return;
    uint32_t c = color & 0x00ffffffu;
    for (int py = top; py < bottom; py++) {
        uint32_t *row = g->canvas.tile + (py - ty) * tw + (left - tx);
        for (int px = left; px < right; px++)
            *row++ = c;
    }
}

void gameng_fill_alpha(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color, uint8_t alpha)
{
    if (!alpha)
        return;
    if (alpha == 255) {
        gameng_fill(g, x, y, w, h, color);
        return;
    }
    if (!g || !g->canvas.tile || w <= 0 || h <= 0)
        return;
    int tx = g->canvas.tx, ty = g->canvas.ty;
    int tw = g->canvas.width, th = g->canvas.height;
    int left = gameng_max(x, tx), top = gameng_max(y, ty);
    int right = gameng_min(x + w, tx + tw), bottom = gameng_min(y + h, ty + th);
    if (right <= left || bottom <= top)
        return;
    for (int py = top; py < bottom; py++) {
        uint32_t *row = g->canvas.tile + (py - ty) * tw + (left - tx);
        for (int px = left; px < right; px++, row++)
            *row = blend_rgb(*row, color, alpha);
    }
}

void gameng_frame(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color)
{
    if (w <= 0 || h <= 0)
        return;
    gameng_fill(g, x, y, w, 1, color);
    gameng_fill(g, x, y + h - 1, w, 1, color);
    gameng_fill(g, x, y, 1, h, color);
    gameng_fill(g, x + w - 1, y, 1, h, color);
}

void gameng_bevel(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t light, uint32_t dark)
{
    if (w <= 0 || h <= 0)
        return;
    gameng_fill(g, x, y, w, 1, light);
    gameng_fill(g, x, y, 1, h, light);
    gameng_fill(g, x, y + h - 1, w, 1, dark);
    gameng_fill(g, x + w - 1, y, 1, h, dark);
}

void gameng_gradient(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t top, uint32_t bottom)
{
    if (!g || !g->canvas.tile || w <= 0 || h <= 0 || !gameng_visible(g, x, y, w, h))
        return;
    int start = gameng_max(y, g->canvas.ty);
    int end = gameng_min(y + h, g->canvas.ty + g->canvas.height);
    unsigned span = (unsigned)gameng_max(1, h - 1);
    for (int py = start; py < end; py++) {
        unsigned t = (unsigned)(py - y);
        uint32_t color = 0;
        for (unsigned shift = 0; shift <= 16; shift += 8) {
            uint32_t a = (top >> shift) & 255u;
            uint32_t b = (bottom >> shift) & 255u;
            color |= ((a * (span - t) + b * t) / span) << shift;
        }
        gameng_fill(g, x, py, w, 1, color);
    }
}

void gameng_line(gameng_gfx_t *g, int x0, int y0, int x1, int y1, uint32_t color)
{
    int min_x = gameng_min(x0, x1), min_y = gameng_min(y0, y1);
    int max_x = gameng_max(x0, x1), max_y = gameng_max(y0, y1);
    if (!g || !gameng_visible(g, min_x, min_y, max_x - min_x + 1, max_y - min_y + 1))
        return;
    int dx = gameng_abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -gameng_abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gameng_pixel(g, x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = err * 2;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void gameng_disc(gameng_gfx_t *g, int cx, int cy, int r, uint32_t color)
{
    if (!g || r < 0 || !gameng_visible(g, cx - r, cy - r, r * 2 + 1, r * 2 + 1))
        return;
    int rr = r * r;
    for (int j = -r, d = 0; j <= r; j++) {
        while ((d + 1) * (d + 1) + j * j <= rr)
            d++;
        while (d * d + j * j > rr)
            d--;
        gameng_fill(g, cx - d, cy + j, d * 2 + 1, 1, color);
    }
}

void gameng_round_rect(gameng_gfx_t *g, int x, int y, int w, int h, uint32_t color)
{
    if (!g || w <= 0 || h <= 0 || !gameng_visible(g, x, y, w, h))
        return;
    if (w < 3 || h < 3) {
        gameng_fill(g, x, y, w, h, color);
        return;
    }
    gameng_fill(g, x + 1, y, w - 2, h, color);
    gameng_fill(g, x, y + 1, 1, h - 2, color);
    gameng_fill(g, x + w - 1, y + 1, 1, h - 2, color);
    gameng_pixel_alpha(g, x, y, color, 96);
    gameng_pixel_alpha(g, x + w - 1, y, color, 96);
    gameng_pixel_alpha(g, x, y + h - 1, color, 96);
    gameng_pixel_alpha(g, x + w - 1, y + h - 1, color, 96);
}

void gameng_blit(gameng_gfx_t *g, int x, int y, int w, int h,
                 const uint32_t *pixels, unsigned src_w, unsigned src_h, unsigned flags)
{
    if (!g || !g->canvas.tile || !pixels || w <= 0 || h <= 0 || !src_w || !src_h)
        return;
    int tx = g->canvas.tx, ty = g->canvas.ty;
    int tw = g->canvas.width, th = g->canvas.height;
    int left = gameng_max(x, tx), top = gameng_max(y, ty);
    int right = gameng_min(x + w, tx + tw), bottom = gameng_min(y + h, ty + th);
    if (right <= left || bottom <= top)
        return;
    bool flip_x = (flags & GAMENG_BLIT_FLIP_X) != 0;
    bool flip_y = (flags & GAMENG_BLIT_FLIP_Y) != 0;
    bool alpha_mode = (flags & GAMENG_BLIT_ALPHA) != 0;
    bool key_mode = (flags & GAMENG_BLIT_KEY) != 0;
    for (int py = top; py < bottom; py++) {
        unsigned sy = (unsigned)(py - y) * src_h / (unsigned)h;
        if (flip_y)
            sy = src_h - 1 - sy;
        const uint32_t *src_row = pixels + sy * src_w;
        uint32_t *dst_row = g->canvas.tile + (py - ty) * tw + (left - tx);
        for (int px = left; px < right; px++, dst_row++) {
            unsigned sx = (unsigned)(px - x) * src_w / (unsigned)w;
            if (flip_x)
                sx = src_w - 1 - sx;
            uint32_t c = src_row[sx];
            uint8_t a = (uint8_t)(c >> 24);
            if (alpha_mode) {
                if (!a)
                    continue;
                *dst_row = a == 255 ? (c & 0x00ffffffu) : blend_rgb(*dst_row, c, a);
            } else if (key_mode) {
                if (!a)
                    continue;
                *dst_row = c & 0x00ffffffu;
            } else {
                *dst_row = c & 0x00ffffffu;
            }
        }
    }
}

void gameng_sprite(gameng_gfx_t *g, int x, int y, int side, const char *rows,
                   int n, const uint32_t *palette, int rotation)
{
    if (!g || !g->canvas.tile || !rows || !palette || side <= 0 || n <= 0)
        return;
    int tx = g->canvas.tx, ty = g->canvas.ty;
    int tw = g->canvas.width, th = g->canvas.height;
    int end_x = gameng_min(side, tx + tw - x);
    if (end_x <= 0 || x >= tx + tw)
        return;
    int start_x = gameng_max(0, tx - x);
    int start_y = gameng_max(0, ty - y);
    int end_y = gameng_min(side, ty + th - y);
    for (int j = start_y; j < end_y; j++) {
        uint32_t *row = g->canvas.tile + (j + y - ty) * tw;
        int b = j * n / side;
        for (int i = start_x; i < end_x; i++) {
            int a = i * n / side;
            int u = (rotation & 1) ? b : a;
            int v = (rotation & 1) ? a : b;
            if (rotation & 2)
                u = n - 1 - u;
            if (rotation == 1 || rotation == 2)
                v = n - 1 - v;
            char id = rows[v * n + u];
            if (id != '.')
                row[i + x - tx] = palette[id - '0'] & 0x00ffffffu;
        }
    }
}

#ifdef GAMENG_HOST
void gameng_text_clipped(gameng_gfx_t *g, int x, int y, int max_w, const char *text, uint32_t color)
{
    (void)g; (void)x; (void)y; (void)max_w; (void)text; (void)color;
}

void gameng_text(gameng_gfx_t *g, int x, int y, const char *text, uint32_t color)
{
    (void)g; (void)x; (void)y; (void)text; (void)color;
}

void gameng_text_bold(gameng_gfx_t *g, int x, int y, const char *text, uint32_t color)
{
    (void)g; (void)x; (void)y; (void)text; (void)color;
}

unsigned gameng_text_width(const gameng_gfx_t *g, const char *text)
{
    (void)g;
    return text ? (unsigned)strlen(text) * 8u : 0u;
}
#else
void gameng_text_clipped(gameng_gfx_t *g, int x, int y, int max_w, const char *text, uint32_t color)
{
    if (!g || !text || max_w <= 0)
        return;
    ciel_canvas_text(&g->canvas, x, y, max_w, text, color);
}

void gameng_text(gameng_gfx_t *g, int x, int y, const char *text, uint32_t color)
{
    if (!g || !text)
        return;
    unsigned w = font_measure(g->canvas.font, text, strlen(text));
    ciel_canvas_text(&g->canvas, x, y, (int)w + 4, text, color);
}

void gameng_text_bold(gameng_gfx_t *g, int x, int y, const char *text, uint32_t color)
{
    if (!g || !text)
        return;
    const font_t *saved = g->canvas.font;
    g->canvas.font = font_ui_bold();
    unsigned w = font_measure(g->canvas.font, text, strlen(text));
    ciel_canvas_text(&g->canvas, x, y, (int)w + 4, text, color);
    g->canvas.font = saved;
}

unsigned gameng_text_width(const gameng_gfx_t *g, const char *text)
{
    if (!text)
        return 0;
    const font_t *f = g ? g->canvas.font : font_ui();
    return font_measure(f, text, strlen(text));
}
#endif

void gameng_number(gameng_gfx_t *g, int x, int y, int value, uint32_t color)
{
    char buf[16];
    unsigned pos = 0;
    unsigned mag;
    if (value < 0) {
        buf[pos++] = '-';
        mag = (unsigned)(-(value + 1)) + 1u;
    } else {
        mag = (unsigned)value;
    }
    char digits[12];
    unsigned count = 0;
    do {
        digits[count++] = (char)('0' + mag % 10u);
        mag /= 10u;
    } while (mag);
    while (count)
        buf[pos++] = digits[--count];
    buf[pos] = '\0';
    gameng_text(g, x, y, buf, color);
}
