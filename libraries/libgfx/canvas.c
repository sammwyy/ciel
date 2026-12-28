#include <ciel/canvas.h>
#include <ciel/text.h>

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

void ciel_canvas_fill(ciel_canvas_t *canvas, int x, int y, int w, int h,
                      uint32_t color)
{
    if (!canvas || w <= 0 || h <= 0)
        return;
    int tx = canvas->tx, ty = canvas->ty, tw = canvas->width, th = canvas->height;
    int left = maximum(x, tx), top = maximum(y, ty);
    int right = minimum(x + w, tx + tw);
    int bottom = minimum(y + h, ty + th);
    if (right <= left || bottom <= top)
        return;
    for (int py = top; py < bottom; py++) {
        uint32_t *row = canvas->tile + (py - ty) * tw + left - tx;
        for (int px = left; px < right; px++)
            *row++ = color;
    }
}

void ciel_canvas_text(ciel_canvas_t *canvas, int x, int y, int max_width,
                      const char *value, uint32_t color)
{
    if (!canvas || !value || max_width < 8 || y >= canvas->ty + canvas->height ||
        y + 16 <= canvas->ty || x >= canvas->tx + canvas->width ||
        x + max_width <= canvas->tx)
        return;
    int tx = canvas->tx, ty = canvas->ty, tw = canvas->width, th = canvas->height;
    int right = minimum((int)canvas->surface_width, x + max_width);
    int first = maximum(0, ty - y), last = minimum(16, ty + th - y);
    ciel_cluster_t state = {0};
    for (; x < tx + tw && x + 8 <= right && *value;) {
        uint32_t ch = (uint8_t)*value;
        if (ch < 128)
            value++;
        else
            value += ciel_utf8_decode(value, 4, &ch);
        if (!ciel_cluster_feed(&state, ch))
            continue;
        int left = x;
        x += 8;
        if (x <= tx || ch == ' ')
            continue;
        const uint8_t *glyph = ciel_font_glyph(canvas->font, ch);
        for (int row = first; row < last; row++) {
            int py = y + row;
            if (!glyph[row])
                continue;
            for (int col = maximum(0, tx - left); col < minimum(8, tx + tw - left); col++)
                if (glyph[row] & (0x80u >> col))
                    canvas->tile[(py - ty) * tw + left + col - tx] = color;
        }
    }
}

void ciel_canvas_frame(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, uint32_t color)
{
    ciel_canvas_fill(canvas, x, y, width, 1, color);
    ciel_canvas_fill(canvas, x, y + height - 1, width, 1, color);
    ciel_canvas_fill(canvas, x, y, 1, height, color);
    ciel_canvas_fill(canvas, x + width - 1, y, 1, height, color);
}

void ciel_canvas_gradient(ciel_canvas_t *canvas, int x, int y, int width,
                           int height, uint32_t top, uint32_t bottom)
{
    if (!canvas || height <= 0 || width <= 0 || x >= canvas->tx + canvas->width ||
        x + width <= canvas->tx)
        return;
    int start = maximum(y, canvas->ty);
    int end = minimum(y + height, canvas->ty + canvas->height);
    for (int py = start; py < end; py++) {
        int t = py - y, d = maximum(1, height - 1);
        uint32_t color = 0;
        for (int shift = 0; shift <= 16; shift += 8) {
            uint32_t a = (top >> shift) & 255u;
            uint32_t b = (bottom >> shift) & 255u;
            color |= ((a * (d - t) + b * t) / (uint32_t)d) << shift;
        }
        ciel_canvas_fill(canvas, x, py, width, 1, color);
    }
}

void ciel_canvas_image(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, const uint32_t *pixels,
                        unsigned source_width, unsigned source_height)
{
    if (!canvas || !pixels || width <= 0 || height <= 0 ||
        !source_width || !source_height)
        return;
    int left = maximum(maximum(x, canvas->tx), 0);
    int top = maximum(maximum(y, canvas->ty), 0);
    int right = minimum(minimum(x + width, canvas->tx + canvas->width),
                        (int)canvas->surface_width);
    int bottom = minimum(minimum(y + height, canvas->ty + canvas->height),
                         (int)canvas->surface_height);
    for (int py = top; py < bottom; py++)
        for (int px = left; px < right; px++) {
            unsigned sx = (unsigned)(px - x) * source_width / (unsigned)width;
            unsigned sy = (unsigned)(py - y) * source_height / (unsigned)height;
            uint32_t color = pixels[sy * source_width + sx];
            unsigned alpha = color >> 24;
            if (!alpha)
                continue;
            uint32_t *target = &canvas->tile[(py - canvas->ty) *
                                                   canvas->width + px - canvas->tx];
            if (alpha == 255) {
                *target = color & 0x00ffffffu;
            } else {
                uint32_t previous = *target, blended = 0;
                for (unsigned shift = 0; shift <= 16; shift += 8) {
                    unsigned a = (color >> shift) & 255u;
                    unsigned b = (previous >> shift) & 255u;
                    blended |= ((a * alpha + b * (255 - alpha)) / 255u) << shift;
                }
                *target = blended;
            }
        }
}
