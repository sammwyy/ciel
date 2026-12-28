#include "browser.h"
#include <ciel/media.h>
#include <stdlib.h>
#include <string.h>

static int read_image(void *ctx, void *data, unsigned n)
{
    html_span_t *s = ctx;
    if (n > s->size)
        n = s->size;
    memcpy(data, s->data, n);
    s->data += n;
    s->size -= n;
    return n;
}

static unsigned le16(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static unsigned be16(const uint8_t *p)
{
    return p[0] << 8 | p[1];
}

/* Only the first GIF frame is needed. Decode sub-blocks directly into
 * indices; the dictionary cannot grow beyond the format's 12-bit codes. */
static bool unpack(const uint8_t *p, const uint8_t *end, uint8_t *dst, unsigned left)
{
    if (p == end || *p < 2 || *p > 8)
        return false;
    unsigned base = *p++, clear = 1u << base, next = clear + 2, bits = base + 1;
    unsigned packed = 0, have = 0, block = 0, previous = clear, first = 0;
    uint16_t prefix[4096];
    uint8_t suffix[4096], stack[4097];
    while (left) {
        while (have < bits) {
            if (!block) {
                if (p == end || !(block = *p++) || block > (unsigned)(end - p))
                    return false;
            }
            packed |= (unsigned)*p++ << have;
            have += 8;
            block--;
        }
        unsigned code = packed & ((1u << bits) - 1);
        packed >>= bits;
        have -= bits;
        if (code == clear) {
            next = clear + 2;
            previous = clear;
            bits = base + 1;
            continue;
        }
        if (code == clear + 1 || code > next || (code == next && previous == clear))
            return false;
        unsigned k = code, n = 0;
        if (k == next) {
            stack[n++] = first;
            k = previous;
        }
        while (k >= clear) {
            if (k < clear + 2 || k >= next || n == 4096)
                return false;
            stack[n++] = suffix[k];
            k = prefix[k];
        }
        first = k;
        stack[n++] = k;
        if (n > left)
            return false;
        left -= n;
        while (n)
            *dst++ = stack[--n];
        if (previous != clear && next < 4096) {
            prefix[next] = previous;
            suffix[next++] = first;
            if (next == (1u << bits) && bits < 12)
                bits++;
        }
        previous = code;
    }
    return true;
}

static bool gif(picture_t *im, const uint8_t *p, unsigned size, unsigned *budget)
{
    if (size < 13)
        return false;
    const uint8_t *end = p + size;
    unsigned w = le16(p + 6), h = le16(p + 8), transparent = 256;
    if (!w || !h || w > 2048 || h > 2048 || w * h > 128 * 1024 || w * h + 1024 > *budget)
        return false;
    unsigned colors = (p[10] & 128) ? 2u << (p[10] & 7) : 0;
    const uint8_t *palette = p + 13;
    if (colors * 3 > (unsigned)(end - palette))
        return false;
    p = palette + 3 * colors;
    while (p < end && *p == 0x21) {
        if (end - p < 3)
            return false;
        if (p[1] == 0xf9 && end - p >= 8 && p[2] == 4 && (p[3] & 1))
            transparent = p[6];
        p += 2;
        while (p != end && *p) {
            unsigned n = *p++;
            if (n > (unsigned)(end - p))
                return false;
            p += n;
        }
        if (p == end)
            return false;
        p++;
    }
    if (end - p < 10 || *p != 0x2c || le16(p + 1) || le16(p + 3) ||
        le16(p + 5) != w || le16(p + 7) != h || (p[9] & 64))
        return false;
    if (p[9] & 128) {
        colors = 2u << (p[9] & 7);
        palette = p + 10;
        if (colors * 3 > (unsigned)(end - palette))
            return false;
        p = palette + 3 * colors;
    } else
        p += 10;
    if (!colors)
        return false;
    uint8_t *indices = malloc(w * h);
    if (!indices || !unpack(p, end, indices, w * h) || !(im->pixels = calloc(256, 4))) {
        free(indices);
        return false;
    }
    for (unsigned i = 0; i < colors; i++, palette += 3)
        if (i != transparent)
            im->pixels[i] = 0xff000000u | palette[0] << 16 | palette[1] << 8 | palette[2];
    im->indices = indices;
    im->width = w;
    im->height = h;
    *budget -= w * h + 1024;
    return true;
}

/* Probe before allocating: a wide strip need not cost a full screen. */
static void bounds(const uint8_t *data, unsigned bytes, unsigned *w, unsigned *h)
{
    if (bytes >= 29 && !memcmp(data, "\x89PNG", 4) && !be16(data + 16) && !be16(data + 20)) {
        *w = be16(data + 18);
        *h = be16(data + 22);
    } else if (bytes > 4 && data[0] == 255 && data[1] == 216) {
        for (unsigned i = 2; i + 9 <= bytes && data[i] == 255;) {
            if (data[i + 1] == 192) {
                *h = be16(data + i + 5);
                *w = be16(data + i + 7);
                return;
            }
            i += 2 + be16(data + i + 2);
        }
    }
}

/* Retain indexed artwork at one byte per pixel instead of four. */
static bool compact(picture_t *im)
{
    unsigned n = im->width * im->height;
    uint8_t *indices = malloc(n);
    if (!indices)
        return false;
    uint32_t palette[256];
    uint16_t slots[512] = {0};
    unsigned used = 0;
    for (unsigned i = 0; i < n; i++) {
        uint32_t c = im->pixels[i];
        unsigned k = (c * 2654435761u) >> 23;
        while (slots[k] && palette[slots[k] - 1] != c)
            k = (k + 1) & 511;
        if (!slots[k]) {
            if (used == 256) {
                free(indices);
                return false;
            }
            palette[used] = c;
            slots[k] = ++used;
        }
        indices[i] = slots[k] - 1;
    }
    uint32_t *table = malloc(1024);
    if (!table) {
        free(indices);
        return false;
    }
    memcpy(table, palette, used * 4);
    free(im->pixels);
    im->pixels = table;
    im->indices = indices;
    return true;
}

void picture_load(picture_t *im, const resource_t *r, unsigned *budget)
{
    const uint8_t *data = (const uint8_t *)r->data;
    if (r->size >= 6 && (!memcmp(data, "GIF87a", 6) || !memcmp(data, "GIF89a", 6))) {
        gif(im, data, r->size, budget);
        return;
    }
    unsigned w = 288, h = 192;
    bounds(data, r->size, &w, &h);
    if (!w || !h || w > 4096 || h > 4096 || *budget < 4096)
        return;
    ciel_load_info_t info;
    unsigned room = *budget;
    if (!ciel_loadinfo(&info)) {
        if (info.memory_free_kib < 640)
            return;
        unsigned free = (info.memory_free_kib - 512) * 1024;
        if (room > free) room = free;
    }
    while (w * h > 256 * 1024 || w * h * 4 > room) {
        w = (w + 1) / 2;
        h = (h + 1) / 2;
    }
    html_span_t stream = {r->data, r->size};
    im->pixels = malloc(w * h * 4);
    if (!im->pixels || ciel_image_fit_stream(read_image, &stream, im->pixels, w, h,
                                              &im->width, &im->height)) {
        free(im->pixels);
        im->pixels = NULL;
        return;
    }
    unsigned n = im->width * im->height;
    if (n >= 4096 && r->size > 25 && data[25] == 3 && compact(im))
        *budget -= n + 1024;
    else
        *budget -= w * h * 4;
}
