#include <ciel/api.h>
#include <ciel/reader.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <sys/mman.h>

enum { GLYPHS = 233, MONO = 13 * GLYPHS, KANA = MONO + 5 * 95,
       SYMBOL = KANA + 256, CAPITAL = SYMBOL + 12, TITLE = CAPITAL + 26,
       INDEX_COUNT = TITLE + 95, INDEX_BYTES = INDEX_COUNT * sizeof(uint32_t) };
static const uint32_t *index_table;
static unsigned length;

void reader_open(void)
{
    if (index_table)
        return;
    int fd = ciel_open("/system/fonts/reader.bin");
    if (fd < 0)
        return;
    uint64_t bytes;
    if (!ciel_file_size(fd, &bytes) && bytes > INDEX_BYTES && bytes < 384 * 1024) {
        void *base = mmap(NULL, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
        if (base != MAP_FAILED) {
            index_table = base;
            length = bytes;
        }
    }
    ciel_close(fd);
}

typedef struct {
    const uint8_t *alpha;
    int w, h, advance;
} glyph_t;

static glyph_t lookup(uint32_t ch, int size, bool bold, bool mono)
{
    static const uint16_t extra[] = {0x2013, 0x2014, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2026, 0x20ac};
    unsigned slot = ch - 32;
    if (slot >= 224) {
        unsigned i = 0;
        while (i < sizeof(extra) / sizeof(*extra) && extra[i] != ch)
            i++;
        slot = 224 + i;
    }
    static const uint16_t symbols[] = {0x25b7, 0x25c6, 0x25cf, 0x2605, 0x2606, 0x2665,
                                      0x2190, 0x2191, 0x2192, 0x2193, 0x25a0, 0x25cb};
    int h = 18;
    unsigned index = INDEX_COUNT;
    if (ch >= 0x3000 && ch < 0x3100)
        index = KANA + ch - 0x3000;
    else if (mono && slot < 95) {
        h = size < 10 ? 10 : size > 14 ? 14 : size;
        index = MONO + (h - 10) * 95 + slot;
    } else if (size >= 36 && !bold && ch >= 'A' && ch <= 'Z') {
        h = 44;
        index = CAPITAL + ch - 'A';
    } else if (size >= 25 && !bold && slot < 95) {
        h = 32;
        index = TITLE + slot;
    } else if (slot < GLYPHS) {
        static const int sizes[] = {11, 12, 13, 14, 16, 18, 28};
        unsigned i = 0;
        while (i < 5 && size > sizes[i]) i++;
        if (size >= 21 && bold) i++;
        h = sizes[i];
        index = (i * 2 + (bold && i != 6)) * GLYPHS + slot;
    } else {
        if (ch == 0x2726 || ch == 0x2727) ch = 0x25c6;
        for (unsigned i = 0; i < sizeof(symbols) / sizeof(*symbols); i++)
            if (symbols[i] == ch)
                index = SYMBOL + i;
    }
    if (index_table && index < INDEX_COUNT) {
        unsigned at = INDEX_BYTES + index_table[index];
        if (at >= INDEX_BYTES && at < length - 3) {
            const uint8_t *data = (const uint8_t *)index_table + at;
            int w = data[0], dx = data[1] | data[2] << 8;
            if (w && w <= 48 && dx <= 48 * 64 && at + 3 + (w * h + 1) / 2 <= length)
                return (glyph_t){data + 3, w, h, dx * size / h};
        }
    }
    return (glyph_t){NULL, 8, 16, size * 38};
}

int reader_fit(const char *s, unsigned bytes, int size, bool bold, bool mono, int limit, unsigned *used)
{
    int width = 0;
    unsigned n = 0;
    ciel_cluster_t cluster = {0};
    while (n < bytes) {
        uint32_t ch;
        unsigned step = ciel_utf8_decode(s + n, bytes - n, &ch);
        if (ciel_cluster_feed(&cluster, ch)) {
            int dx = lookup(ch, size, bold, mono).advance;
            if (n && width + dx > limit * 64)
                break;
            width += dx;
        }
        n += step;
    }
    *used = n;
    return width;
}

static uint32_t blend(uint32_t fg, uint32_t bg, unsigned a)
{
    if (a == 15)
        return fg;
    uint32_t result = 0;
    for (unsigned shift = 0; shift < 24; shift += 8) {
        unsigned f = (fg >> shift) & 255, b = (bg >> shift) & 255;
        result |= ((a * f + (15 - a) * b + 7) / 15) << shift;
    }
    return result;
}

void reader_paint(ciel_canvas_t *c, const reader_run_t *b, int y, uint32_t color)
{
    if (b->size <= 0 || b->size > 256 || b->w <= 0 || y > c->ty + c->height ||
        y + b->size + 1 <= c->ty)
        return;
    int x = b->x, pen = 32 + b->fraction;
    if (b->size <= 14)
        y++;
    unsigned n = b->bytes;
    ciel_cluster_t cluster = {0};
    for (unsigned i = 0; i < n && x < b->x + b->w && x < c->tx + c->width;) {
        uint32_t ch;
        i += ciel_utf8_decode(b->text + i, n - i, &ch);
        if (!ciel_cluster_feed(&cluster, ch))
            continue;
        glyph_t g = lookup(ch, b->size, b->bold, b->mono);
        const uint8_t *fallback = g.alpha ? NULL : font_glyph(c->font, ch);
        int width = g.alpha ? (g.w * b->size + g.h / 2) / g.h : (g.advance + 32) / 64;
        if (b->scale)
            width = (width * b->scale + 32) / 64;
        if (x + width + 6 > c->tx)
            for (int row = 0; row < b->size; row++) {
                int py = y + row - c->ty;
                if (py < 0 || py >= c->height)
                    continue;
                int sy = row * g.h / b->size;
                int left = x - c->tx + (b->italic ? (b->size - row) / 5 : 0);
                for (int col = 0; col < width && x + col < b->x + b->w; col++) {
                    if (left + col < 0 || left + col >= c->width)
                        continue;
                    int sx = col * g.w / width;
                    unsigned k = sy * g.w + sx;
                    unsigned a = g.alpha ? (g.alpha[k / 2] >> ((k & 1) ? 0 : 4)) & 15 :
                                 (fallback[sy] & (128 >> sx)) ? 15 : 0;
                    if (a) {
                        uint32_t *pixel = &c->tile[py * c->width + left + col];
                        *pixel = blend(color, *pixel, a);
                    }
                }
            }
        pen += b->scale ? g.advance * (int)b->scale / 64 : g.advance;
        x = b->x + pen / 64;
    }
}
