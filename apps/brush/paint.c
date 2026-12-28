#include "paint.h"
#include <stdlib.h>
#include <string.h>

enum { SIDE = 16, HISTORY_BYTES = 512 * 1024 };

struct tile {
    tile_t *next;
    int x, y;
    bool solid;
    uint32_t data[];
};

struct edit {
    edit_t *next;
    tile_t *tiles;
    image_t alternate;
    unsigned revision, bytes;
};

uint32_t over(uint32_t dst, uint32_t src)
{
    unsigned a = src >> 24, b = dst >> 24;
    if (!a)
        return dst;
    if (a == 255 || !b)
        return src;
    unsigned s = a * 255, t = b * (255 - a), sum = s + t;
    uint32_t result = ((sum + 127) / 255) << 24;
    for (int shift = 0; shift < 24; shift += 8)
        result |= ((((src >> shift) & 255) * s + ((dst >> shift) & 255) * t + sum / 2) / sum) << shift;
    return result;
}

image_t image_create(int w, int h)
{
    if (w < 1 || h < 1 || w > 4096 || h > 4096)
        return (image_t){0};
    return (image_t){w, h, calloc(w * h, sizeof(uint32_t))};
}

image_t extract(image_t src, rect_t r)
{
    image_t copy = image_create(r.w, r.h);
    if (!copy.pixels)
        return copy;
    int left = max(0, -r.x), right = min(r.w, src.w - r.x);
    if (left < right)
        for (int y = max(0, -r.y); y < min(r.h, src.h - r.y); y++)
            memcpy(copy.pixels + y * r.w + left, src.pixels + (y + r.y) * src.w + (left + r.x),
                   (right - left) * 4);
    return copy;
}

static void discard(document_t *d, edit_t **head)
{
    while (*head) {
        edit_t *e = *head;
        *head = e->next;
        while (e->tiles) {
            tile_t *t = e->tiles;
            e->tiles = t->next;
            free(t);
        }
        d->bytes -= e->bytes;
        free(e->alternate.pixels);
        free(e);
    }
}

void replace_image(document_t *d, image_t image)
{
    cancel_edit(d);
    discard(d, &d->undo);
    discard(d, &d->redo);
    free(d->image.pixels);
    *d = (document_t){.image = image};
}

static void record(document_t *d, edit_t *e)
{
    discard(d, &d->redo);
    e->revision = d->revision;
    d->revision = ++d->sequence;
    e->next = d->undo;
    d->undo = e;
    d->bytes += e->bytes;
    unsigned keep = e->bytes;
    while (e->next && keep + e->next->bytes <= HISTORY_BYTES) {
        e = e->next;
        keep += e->bytes;
    }
    discard(d, &e->next);
}

bool resize_image(document_t *d, rect_t area)
{
    edit_t *e = calloc(1, sizeof(*e));
    if (!e)
        return false;
    image_t next = extract(d->image, area);
    if (!next.pixels) {
        free(e);
        return false;
    }
    e->alternate = d->image;
    e->bytes = sizeof(*e) + d->image.w * d->image.h * 4;
    d->image = next;
    record(d, e);
    return true;
}

bool begin_edit(document_t *d)
{
    if (d->active)
        return false;
    int cols = (d->image.w + SIDE - 1) / SIDE, rows = (d->image.h + SIDE - 1) / SIDE;
    d->failed = false;
    d->active = calloc(1, sizeof(edit_t));
    d->tiles = calloc(cols * rows, sizeof(tile_t *));
    if (!d->active || !d->tiles) {
        cancel_edit(d);
        return false;
    }
    return true;
}

void cancel_edit(document_t *d)
{
    if (d->active) {
        image_t im = d->image;
        for (tile_t *t = d->active->tiles; t; t = t->next)
            for (int y = 0; y < min(SIDE, im.h - t->y); y++)
                memcpy(im.pixels + (t->y + y) * im.w + t->x, t->data + y * SIDE,
                       min(SIDE, im.w - t->x) * 4);
        discard(d, &d->active);
    }
    free(d->tiles);
    d->tiles = NULL;
    d->failed = false;
}

/* During a drag each touched tile holds the original pixels. Blend against
 * them, not against previous samples of the same translucent stroke. */
static void put_pixel(document_t *d, int x, int y, uint32_t color, bool composite)
{
    image_t im = d->image;
    if ((unsigned)x >= (unsigned)im.w || (unsigned)y >= (unsigned)im.h || d->failed)
        return;
    int slot = (y / SIDE) * ((im.w + SIDE - 1) / SIDE) + x / SIDE;
    tile_t *t = d->tiles[slot];
    if (!t) {
        t = malloc(sizeof(*t) + SIDE * SIDE * 4);
        if (!t) {
            d->failed = true;
            return;
        }
        t->x = x - x % SIDE;
        t->y = y - y % SIDE;
        for (int i = 0; i < min(SIDE, im.h - t->y); i++)
            memcpy(t->data + i * SIDE, im.pixels + (t->y + i) * im.w + t->x,
                   min(SIDE, im.w - t->x) * 4);
        t->next = d->active->tiles;
        d->active->tiles = d->tiles[slot] = t;
    }
    uint32_t old = composite ? im.pixels[y * im.w + x] : t->data[(y % SIDE) * SIDE + x % SIDE];
    im.pixels[y * im.w + x] = color >> 24 ? over(old, color) : 0;
}

void pixel(document_t *d, int x, int y, uint32_t color)
{
    put_pixel(d, x, y, color, false);
}

bool commit_edit(document_t *d)
{
    if (!d->active || d->failed) {
        cancel_edit(d);
        return false;
    }
    free(d->tiles);
    d->tiles = NULL;
    edit_t *e = d->active;
    d->active = NULL;
    image_t im = d->image;
    e->bytes = sizeof(*e);
    /* XOR is its own inverse. Solid fills need just one word per tile. */
    tile_t **link = &e->tiles;
    while (*link) {
        tile_t *t = *link;
        t->solid = true;
        for (int y = 0; y < min(SIDE, im.h - t->y); y++)
            for (int x = 0; x < min(SIDE, im.w - t->x); x++) {
                uint32_t delta = (t->data[y * SIDE + x] ^= im.pixels[(t->y + y) * im.w + t->x + x]);
                if (delta != t->data[0])
                    t->solid = false;
            }
        if (t->solid && !t->data[0]) {
            *link = t->next;
            free(t);
            continue;
        }
        if (t->solid) {
            /* Shrinking in place would pin the page containing every tile. */
            tile_t *small = malloc(sizeof(*t) + 4);
            if (small) {
                memcpy(small, t, sizeof(*t) + 4);
                free(t);
                *link = t = small;
            } else
                t->solid = false;
        }
        e->bytes += sizeof(*t) + (t->solid ? 4 : SIDE * SIDE * 4);
        link = &t->next;
    }
    if (e->tiles)
        record(d, e);
    else
        free(e);
    return true;
}

void history(document_t *d, bool redo)
{
    edit_t **from = redo ? &d->redo : &d->undo, **to = redo ? &d->undo : &d->redo;
    edit_t *e = *from;
    if (!e || d->active)
        return;
    image_t im = d->image;
    if (e->alternate.pixels) {
        d->image = e->alternate;
        e->alternate = im;
        d->bytes -= e->bytes;
        e->bytes = sizeof(*e) + im.w * im.h * 4;
        d->bytes += e->bytes;
    }
    for (tile_t *t = e->tiles; t; t = t->next)
        for (int y = 0; y < min(SIDE, im.h - t->y); y++)
            for (int x = 0; x < min(SIDE, im.w - t->x); x++)
                im.pixels[(t->y + y) * im.w + t->x + x] ^= t->data[t->solid ? 0 : y * SIDE + x];
    unsigned revision = d->revision;
    d->revision = e->revision;
    e->revision = revision;
    *from = e->next;
    e->next = *to;
    *to = e;
}

static int random_offset(int radius)
{
    static unsigned seed = 725;
    seed = seed * 1664525 + 1013904223;
    return (int)((seed >> 8) % (2 * radius + 1)) - radius;
}

static void dab(document_t *d, pen_t p, int x, int y)
{
    int r = p.size / 2;
    if (p.tool == SPRAY) {
        r = p.size + 3;
        for (int i = 0; i < r; i++) {
            int u = random_offset(r), v = random_offset(r);
            if (u * u + v * v <= r * r)
                pixel(d, x + u, y + v, p.color);
        }
        return;
    }
    for (int v = -r; v <= r; v++)
        for (int u = -r; u <= r; u++) {
            if (p.tip == ROUND && u * u + v * v > r * r + r / 2)
                continue;
            if (p.tip == NIB && abs(u + v) > r / 4)
                continue;
            pixel(d, x + u, y + v, p.tool == ERASER ? 0 : p.color);
        }
}

void stroke(document_t *d, pen_t p, int x, int y, int end_x, int end_y)
{
    int dx = abs(end_x - x), dy = -abs(end_y - y), err = dx + dy;
    int sx = x < end_x ? 1 : -1, sy = y < end_y ? 1 : -1;
    for (;;) {
        dab(d, p, x, y);
        if (x == end_x && y == end_y)
            break;
        int step = 2 * err;
        if (step >= dy) {
            err += dy;
            x += sx;
        }
        if (step <= dx) {
            err += dx;
            y += sy;
        }
    }
}

void shape(document_t *d, pen_t p, int x, int y, int ex, int ey)
{
    if (p.tool == LINE || x == ex || y == ey) {
        stroke(d, p, x, y, ex, ey);
        return;
    }
    int left = min(x, ex), top = min(y, ey), w = abs(x - ex), h = abs(y - ey);
    int last = 0, inset = w / 2;
    for (int i = 0; i <= h; i++) {
        if (p.tool == ELLIPSE) {
            int64_t yy = 2 * i - h;
            int64_t limit = (int64_t)w * w * (h * h - yy * yy);
            while (inset > 0 && (int64_t)(w - 2 * inset + 2) * (w - 2 * inset + 2) * h * h <= limit)
                inset--;
            while (inset < w / 2 && (int64_t)(w - 2 * inset) * (w - 2 * inset) * h * h > limit)
                inset++;
        } else
            inset = p.tool == TRIANGLE ? (h - i) * w / (2 * h) : 0;
        int a = left + inset, b = left + w - inset;
        if (p.filled || !i || i == h) {
            for (int j = a; j <= b; j++)
                if (p.filled)
                    pixel(d, j, top + i, p.color);
                else
                    dab(d, p, j, top + i);
        }
        if (i && !p.filled) {
            stroke(d, p, left + last, top + i - 1, a, top + i);
            stroke(d, p, left + w - last, top + i - 1, b, top + i);
        }
        last = inset;
    }
}

void flood(document_t *d, int x, int y, uint32_t color)
{
    image_t im = d->image;
    uint32_t target = im.pixels[y * im.w + x];
    if (target == (color >> 24 ? over(target, color) : 0))
        return;
    /* One seed per adjacent run, never recursion proportional to area. */
    int count = 0, capacity = 64;
    int *stack = malloc(capacity * sizeof(int));
    if (!stack) {
        d->failed = true;
        return;
    }
    stack[count++] = y * im.w + x;
    while (count && !d->failed) {
        int pos = stack[--count];
        if (im.pixels[pos] != target)
            continue;
        y = pos / im.w;
        x = pos % im.w;
        while (x && im.pixels[y * im.w + x - 1] == target)
            x--;
        bool run[2] = {false, false};
        for (; x < im.w && im.pixels[y * im.w + x] == target; x++) {
            pixel(d, x, y, color);
            for (int i = 0; i < 2; i++) {
                int row = y + (i ? 1 : -1), seed = row * im.w + x;
                bool match = row >= 0 && row < im.h && im.pixels[seed] == target;
                if (match && !run[i]) {
                    if (count == capacity) {
                        int *grown = realloc(stack, (capacity *= 2) * sizeof(int));
                        if (!grown) {
                            d->failed = true;
                            free(stack);
                            return;
                        }
                        stack = grown;
                    }
                    stack[count++] = seed;
                }
                run[i] = match;
            }
        }
    }
    free(stack);
}

void paste(document_t *d, image_t src, int x, int y)
{
    for (int j = max(0, -y); j < min(src.h, d->image.h - y); j++)
        for (int i = max(0, -x); i < min(src.w, d->image.w - x); i++) {
            uint32_t value = src.pixels[j * src.w + i];
            if (value >> 24)
                put_pixel(d, x + i, y + j, value, true);
        }
}

void clear_area(document_t *d, rect_t r)
{
    for (int y = r.y; y < r.y + r.h; y++)
        for (int x = r.x; x < r.x + r.w; x++)
            pixel(d, x, y, 0);
}
