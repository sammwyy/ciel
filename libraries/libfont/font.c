#include <ciel/errors.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <font.h>

extern const uint8_t font8x16[256][16];

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* At most 32 probes per lookup, even on a pathological Unicode table. */
static unsigned lookup(const ciel_font_t *f, uint32_t scalar)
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

int ciel_font_psf2(ciel_font_t *out, const void *data, size_t bytes,
                   ciel_glyph_map_t *map, unsigned capacity)
{
    const uint8_t *p = data;
    if (!out || !data || bytes < 32 || le32(p) != 0x864ab572 || le32(p + 4) != 0)
        return CIEL_ERR_INVALID;
    unsigned header = le32(p + 8), flags = le32(p + 12), count = le32(p + 16);
    if (flags > 1 || le32(p + 20) != 16 || le32(p + 24) != 16 || le32(p + 28) != 8)
        return CIEL_ERR_UNSUPPORTED;
    if (header < 32 || header > bytes || !count || count > (bytes - header) / 16)
        return CIEL_ERR_INVALID;
    ciel_font_t font = {.glyphs = p + header, .count = count};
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
                    map[index] = (ciel_glyph_map_t){scalar, i + 1};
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

const uint8_t *ciel_font_glyph(const ciel_font_t *font, uint32_t scalar)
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

void ciel_font_metrics(const ciel_font_t *font, ciel_font_metrics_t *out)
{
    (void)font;
    if (out)
        *out = (ciel_font_metrics_t){.width = 8, .height = 16, .ascent = 13, .descent = 3};
}

unsigned ciel_font_measure(const ciel_font_t *font, const char *utf8, size_t max_bytes)
{
    (void)font;
    if (!utf8)
        return 0;
    size_t len = 0;
    while (len < max_bytes && utf8[len])
        len++;
    return (unsigned)(ciel_utf8_cells(utf8, len) * 8);
}

unsigned ciel_font_draw(const ciel_font_t *font, const ciel_font_surface_t *s,
                        int x, int y, int max_width, const char *value, uint32_t color)
{
    if (!s || !s->pixels || !value || max_width < 8)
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
        const uint8_t *glyph = ciel_font_glyph(font, ch);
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
