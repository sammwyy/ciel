#include <ciel/canvas.h>
#include <stdbool.h>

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
    size_t span = (size_t)(right - left);
    for (int py = top; py < bottom; py++) {
        uint32_t *row = canvas->tile + (py - ty) * tw + left - tx;
#ifdef __i386__
        size_t count = span;
        __asm__ volatile("cld; rep stosl"
                         : "+D"(row), "+c"(count)
                         : "a"(color)
                         : "memory");
#else
        for (size_t i = 0; i < span; i++)
            row[i] = color;
#endif
    }
}

void ciel_canvas_text(ciel_canvas_t *canvas, int x, int y, int max_width,
                      const char *value, uint32_t color)
{
    if (!canvas)
        return;
    font_surface_t surface = {
        .pixels = canvas->tile, .stride = canvas->width,
        .tx = canvas->tx, .ty = canvas->ty,
        .width = canvas->width, .height = canvas->height,
        .surface_width = canvas->surface_width,
    };
    font_draw(canvas->font, &surface, x, y, max_width, value, color);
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

void ciel_canvas_image_alpha(ciel_canvas_t *canvas, int x, int y, int width,
                             int height, const uint32_t *pixels,
                             unsigned source_width, unsigned source_height,
                             unsigned opacity)
{
    if (!canvas || !pixels || width <= 0 || height <= 0 ||
        !source_width || !source_height || !opacity)
        return;
    if (opacity > 255)
        opacity = 255;
    int left = maximum(maximum(x, canvas->tx), 0);
    int top = maximum(maximum(y, canvas->ty), 0);
    int right = minimum(minimum(x + width, canvas->tx + canvas->width),
                        (int)canvas->surface_width);
    int bottom = minimum(minimum(y + height, canvas->ty + canvas->height),
                         (int)canvas->surface_height);
    if (right <= left || bottom <= top)
        return;
    bool unscaled = (unsigned)width == source_width && (unsigned)height == source_height;
    for (int py = top; py < bottom; py++) {
        unsigned sy = unscaled ? (unsigned)(py - y)
                               : (unsigned)(py - y) * source_height / (unsigned)height;
        const uint32_t *src_row = pixels + sy * source_width;
        uint32_t *dst_row = &canvas->tile[(py - canvas->ty) * canvas->width - canvas->tx];
        for (int px = left; px < right; px++) {
            unsigned sx = unscaled ? (unsigned)(px - x)
                                   : (unsigned)(px - x) * source_width / (unsigned)width;
            uint32_t color = src_row[sx];
            unsigned sa = color >> 24;
            unsigned alpha = opacity == 255 ? sa : ((sa * opacity + 128u) >> 8);
            if (!alpha)
                continue;
            uint32_t *target = &dst_row[px];
            if (alpha == 255) {
                *target = color & 0x00ffffffu;
            } else {
                uint32_t d = *target;
                unsigned t = alpha + (alpha >> 7);
                unsigned rb = ((d & 0xff00ffu) * (256u - t) + (color & 0xff00ffu) * t + 0x800080u) >> 8;
                unsigned g = ((d & 0x00ff00u) * (256u - t) + (color & 0x00ff00u) * t + 0x008000u) >> 8;
                *target = (rb & 0xff00ffu) | (g & 0x00ff00u);
            }
        }
    }
}

void ciel_canvas_image(ciel_canvas_t *canvas, int x, int y, int width,
                        int height, const uint32_t *pixels,
                        unsigned source_width, unsigned source_height)
{
    ciel_canvas_image_alpha(canvas, x, y, width, height,
                            pixels, source_width, source_height, 255);
}
