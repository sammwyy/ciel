#include <ciel/errors.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <font.h>
#include "../../resources/font_aa.h"

extern const uint8_t font8x16[256][16];

static const font_t builtin_ui_font;
static const font_t builtin_ui_bold_font;

const font_t *font_ui(void) { return &builtin_ui_font; }
const font_t *font_ui_bold(void) { return &builtin_ui_bold_font; }

static const font_aa_face_t *builtin_aa_face(const font_t *font)
{
    if (font == &builtin_ui_font)
        return &font_aa_ui;
    if (font == &builtin_ui_bold_font)
        return &font_aa_ui_bold;
    if (!font)
        return &font_aa_mono;
    return NULL;
}

static inline uint32_t blend_rgb(uint32_t bg, uint32_t fg, unsigned t)
{
    unsigned rb = ((bg & 0xff00ffu) * (256u - t) + (fg & 0xff00ffu) * t + 0x800080u) >> 8;
    unsigned g = ((bg & 0x00ff00u) * (256u - t) + (fg & 0x00ff00u) * t + 0x008000u) >> 8;
    return (rb & 0xff00ffu) | (g & 0x00ff00u);
}

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* At most 32 probes per lookup, even on a pathological Unicode table. */
static unsigned lookup(const font_t *f, uint32_t scalar)
{
    unsigned at = (scalar * 2654435761u) % f->capacity;
    for (unsigned i = 0; i < 32; i++) {
        if (!f->map[at].slot || f->map[at].scalar == scalar)
            return at;
        if (++at == f->capacity)
            at = 0;
    }
    return f->capacity;
}

int font_psf2(font_t *out, const void *data, size_t bytes,
                   glyph_map_t *map, unsigned capacity)
{
    const uint8_t *p = data;
    if (!out || !data || bytes < 32 || le32(p) != 0x864ab572 || le32(p + 4) != 0)
        return CIEL_ERR_INVALID;
    unsigned header = le32(p + 8), flags = le32(p + 12), count = le32(p + 16);
    if (flags > 1 || le32(p + 20) != 16 || le32(p + 24) != 16 || le32(p + 28) != 8)
        return CIEL_ERR_UNSUPPORTED;
    if (header < 32 || header > bytes || !count || count > (bytes - header) / 16)
        return CIEL_ERR_INVALID;
    font_t font = {.glyphs = p + header, .count = count};
    size_t at = header + 16 * count;
    if (flags) {
        if (!map || !capacity || capacity > SIZE_MAX / sizeof(*map))
            return CIEL_ERR_NO_MEMORY;
        memset(map, 0, capacity * sizeof(*map));
        font.map = map;
        font.capacity = capacity;
        for (unsigned i = 0; i < count; i++) {
            int sequence = 0;
            while (at < bytes && p[at] != 0xff) {
                if (p[at] == 0xfe) {
                    sequence = 1;
                    at++;
                    continue;
                }
                uint32_t scalar;
                size_t n = ciel_utf8_decode(p + at, bytes - at, &scalar);
                if (n == 1 && p[at] >= 128)
                    return CIEL_ERR_INVALID;
                at += n;
                if (sequence)
                    continue;
                unsigned index = lookup(&font, scalar);
                if (index == capacity)
                    return CIEL_ERR_NO_MEMORY;
                if (!map[index].slot)
                    map[index] = (glyph_map_t){scalar, i + 1};
            }
            if (at == bytes)
                return CIEL_ERR_INVALID;
            at++;
        }
    }
    if (at != bytes)
        return CIEL_ERR_INVALID;
    *out = font;
    return 0;
}

const uint8_t *font_glyph(const font_t *font, uint32_t scalar)
{
    if (font && font->render) {
        const uint8_t *rows = font->render(font->context, scalar);
        if (rows)
            return rows;
    }
    if (font && font->glyphs) {
        if (!font->map) {
            if (scalar < font->count)
                return font->glyphs + scalar * 16;
        } else {
            unsigned at = lookup(font, scalar);
            if (at < font->capacity && font->map[at].slot)
                return font->glyphs + (font->map[at].slot - 1) * 16;
        }
    }
    return font8x16[scalar <= 255 ? scalar : '?'];
}

void font_metrics(const font_t *font, font_metrics_t *out)
{
    (void)font;
    if (out)
        *out = (font_metrics_t){.width = 8, .height = 16, .ascent = 13, .descent = 3};
}

unsigned font_measure(const font_t *font, const char *utf8, size_t max_bytes)
{
    if (!utf8)
        return 0;
    const font_aa_face_t *face = builtin_aa_face(font);
    if (face == &font_aa_ui || face == &font_aa_ui_bold) {
        size_t pos = 0;
        unsigned width = 0;
        ciel_cluster_t state = {0};
        while (pos < max_bytes && utf8[pos]) {
            uint32_t ch = (uint8_t)utf8[pos];
            if (ch < 128)
                pos++;
            else
                pos += ciel_utf8_decode(utf8 + pos, max_bytes - pos, &ch);
            if (!ciel_cluster_feed(&state, ch))
                continue;
            width += face->glyphs[ch <= 255 ? ch : '?'].advance;
        }
        return width;
    }
    size_t len = 0;
    while (len < max_bytes && utf8[len])
        len++;
    return (unsigned)(ciel_utf8_cells(utf8, len) * 8);
}

unsigned font_draw(const font_t *font, const font_surface_t *s,
                        int x, int y, int max_width, const char *value, uint32_t color)
{
    if (!s || !s->pixels || !value || max_width <= 0)
        return 0;
    const font_aa_face_t *face = builtin_aa_face(font);
    if (face) {
        int start_x = x;
        int right = minimum(s->surface_width, x + max_width);
        int tx = s->tx, ty = s->ty, tw = s->width, th = s->height;
        int visible = y < ty + th && y + (int)face->height > ty && x < tx + tw && right > tx;
        ciel_cluster_t state = {0};
        while (*value) {
            uint32_t ch = (uint8_t)*value;
            if (ch < 128)
                value++;
            else
                value += ciel_utf8_decode(value, 4, &ch);
            if (!ciel_cluster_feed(&state, ch))
                continue;
            const font_aa_glyph_t *g = &face->glyphs[ch <= 255 ? ch : '?'];
            if (x + (int)g->advance > right)
                break;
            int left = x;
            x += g->advance;
            if (!visible || !g->width || !g->height)
                continue;
            int gx = left + g->xoff, gy = y + g->yoff;
            int c0 = maximum(0, tx - gx), c1 = minimum((int)g->width, tx + tw - gx);
            int r0 = maximum(0, ty - gy), r1 = minimum((int)g->height, ty + th - gy);
            if (c0 >= c1 || r0 >= r1)
                continue;
            const uint8_t *src = face->pixels + g->offset;
            for (int row = r0; row < r1; row++) {
                uint32_t *dst = s->pixels + (gy + row - ty) * s->stride + (gx - tx);
                unsigned base = (unsigned)row * g->width;
                for (int col = c0; col < c1; col++) {
                    unsigned idx = base + (unsigned)col;
                    uint8_t byte = src[idx >> 1];
                    unsigned a = (idx & 1u) ? (byte & 0x0fu) : (byte >> 4);
                    if (!a)
                        continue;
                    if (a == 15u)
                        dst[col] = color;
                    else
                        dst[col] = blend_rgb(dst[col], color, (a * 256u + 7u) / 15u);
                }
            }
        }
        return (unsigned)(x - start_x);
    }
    if (max_width < 8)
        return 0;
    int start_x = x;
    int right = minimum(s->surface_width, x + max_width);
    int tx = s->tx, ty = s->ty, tw = s->width, th = s->height;
    int visible = y < ty + th && y + 16 > ty && x < tx + tw && x + max_width > tx;
    int first = maximum(0, ty - y), last = minimum(16, ty + th - y);
    ciel_cluster_t state = {0};
    for (; x + 8 <= right && *value;) {
        uint32_t ch = (uint8_t)*value;
        if (ch < 128)
            value++;
        else
            value += ciel_utf8_decode(value, 4, &ch);
        if (!ciel_cluster_feed(&state, ch))
            continue;
        int left = x;
        x += 8;
        if (!visible || left >= tx + tw || x <= tx || ch == ' ')
            continue;
        const uint8_t *glyph = font_glyph(font, ch);
        for (int row = first; row < last; row++) {
            int py = y + row;
            if (!glyph[row])
                continue;
            for (int col = maximum(0, tx - left); col < minimum(8, tx + tw - left); col++)
                if (glyph[row] & (0x80u >> col))
                    s->pixels[(py - ty) * s->stride + left + col - tx] = color;
        }
    }
    return (unsigned)(x - start_x);
}
