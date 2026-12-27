#include <ciel/canvas.h>
#include <ciel/errors.h>
#include <ciel/string.h>
#include <ciel/text.h>

extern const uint8_t font8x16[256][16];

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
    if (!out || !data || bytes < 32 || le32(p) != 0x864ab572 || le32(p+4) != 0)
        return CIEL_ERR_INVALID;
    unsigned header = le32(p+8), flags = le32(p+12), count = le32(p+16);
    if (flags > 1 || le32(p+20) != 16 || le32(p+24) != 16 || le32(p+28) != 8)
        return CIEL_ERR_UNSUPPORTED;
    if (header < 32 || header > bytes || !count || count > (bytes-header)/16)
        return CIEL_ERR_INVALID;
    ciel_font_t font = {.glyphs = p + header, .count = count};
    size_t at = header + 16*count;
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
