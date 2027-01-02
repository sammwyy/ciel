/* Opaque window backing store. A slot owns its last published image and,
 * only while it changes, a replacement. The BSP serializes upload and paint. */
#include "tiles.h"
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/sched/parallel.h>

enum { TW = CIEL_GUI_TILE_MAX_WIDTH, TH = CIEL_GUI_TILE_MAX_HEIGHT };
/* Keep the old worst-case pixel budget, independent of desktop geometry. */
enum { MAX_WORDS = 3 * 1024 * 1024 / sizeof(uint32_t) };

typedef struct {
    unsigned words;
    uint32_t data[];
} image_t;

/* Single-owner BSP slab. A solid tile is immutable and independent of
 * geometry, so all surfaces and both generations can share one slot. */
enum { COLORS = 32, STRIDE = sizeof(image_t) + sizeof(uint32_t) };
static uint8_t *solids;
static unsigned refs[COLORS], occupied;

static image_t *solid_image(uint32_t color)
{
    if (!solids)
        solids = kmalloc(COLORS * STRIDE);
    if (solids) {
        int free_slot = -1;
        for (unsigned i = 0; i < COLORS; i++) {
            image_t *img = (image_t *)(solids + i * STRIDE);
            if (!refs[i])
                free_slot = i;
            else if (img->data[0] == color) {
                refs[i]++;
                return img;
            }
        }
        if (free_slot >= 0) {
            image_t *img = (image_t *)(solids + free_slot * STRIDE);
            refs[free_slot] = 1;
            occupied++;
            img->words = 1;
            img->data[0] = color;
            return img;
        }
    }
    image_t *img = kmalloc(STRIDE);
    if (img) {
        img->words = 1;
        img->data[0] = color;
    }
    return img;
}

static void release(image_t *img)
{
    if (!img)
        return;
    uintptr_t offset = (uintptr_t)img - (uintptr_t)solids;
    if (!solids || offset >= COLORS * STRIDE) {
        kfree(img);
        return;
    }
    if (!--refs[offset / STRIDE] && !--occupied) {
        kfree(solids);
        solids = NULL;
    }
}

typedef struct {
    image_t *front, *next;
} slot_t;

struct tile_surface {
    unsigned width, height, cols, rows;
    size_t bytes;
    unsigned front_words, pending_words;
    slot_t slots[];
};

tile_surface_t *tiles_create(unsigned width, unsigned height)
{
    if (!width || !height || width > CIEL_GUI_SURFACE_MAX_WIDTH ||
        height > CIEL_GUI_SURFACE_MAX_HEIGHT)
        return NULL;
    unsigned cols = (width + TW - 1) / TW, rows = (height + TH - 1) / TH;
    size_t bytes = sizeof(tile_surface_t) + cols * rows * sizeof(slot_t);
    tile_surface_t *s = kcalloc(1, bytes);
    if (s)
        *s = (tile_surface_t){width, height, cols, rows, bytes, 0, 0};
    return s;
}

void tiles_free(tile_surface_t *s)
{
    if (!s)
        return;
    for (unsigned i = 0; i < s->cols * s->rows; i++) {
        release(s->slots[i].front);
        release(s->slots[i].next);
    }
    kfree(s);
}

size_t tiles_bytes(const tile_surface_t *s)
{
    return s ? s->bytes : 0;
}

static size_t bytes(const image_t *img)
{
    return img ? sizeof(*img) + img->words * sizeof(uint32_t) : 0;
}

void tiles_cancel(tile_surface_t *s)
{
    s->pending_words = s->front_words;
    for (unsigned i = 0; i < s->cols * s->rows; i++) {
        slot_t *slot = s->slots + i;
        s->bytes -= bytes(slot->next);
        release(slot->next);
        slot->next = NULL;
    }
}

/* XRGB leaves the high byte free for run length minus one. Stop counting
 * early on photographs: raw pixels are cheaper to copy than dense runs. */
static image_t *pack(const uint32_t *src, unsigned n)
{
    /* A single word denotes a solid tile, even for runs longer than 256. */
    unsigned same = 1;
    while (same < n && src[same] == src[0])
        same++;
    if (same == n)
        return solid_image(src[0] & 0xffffff);
    unsigned words = 1;
    for (unsigned i = 1, run = 1; i < n; i++) {
        if (src[i] == src[i - 1] && run < 256) {
            run++;
        } else {
            run = 1;
            if (++words >= n / 2) {
                words = n;
                break;
            }
        }
    }
    image_t *img = kmalloc(sizeof(*img) + words * sizeof(uint32_t));
    if (!img)
        return NULL;
    img->words = words;
    if (words == n) {
        memcpy(img->data, src, n * sizeof(uint32_t));
        return img;
    }
    unsigned i = 0;
    for (unsigned j = 0; j < words; j++) {
        if (i >= n) {
            kfree(img);
            return NULL;
        }
        unsigned first = i;
        uint32_t color = src[i++];
        while (i < n && i - first < 256 && src[i] == color)
            i++;
        img->data[j] = (color & 0xffffff) | ((i - first - 1) << 24);
    }
    if (i != n) {
        kfree(img);
        return NULL;
    }
    return img;
}

/* Decode straight into the clipped back buffer, without a full-window copy. */
static void blit(const image_t *img, unsigned w, unsigned h, rect_t r,
                 uint32_t *dst, unsigned pitch)
{
    if (img->words == 1) {
        uint32_t color = img->data[0];
        for (int y = 0; y < r.h; y++) {
            uint32_t *row = dst + y * pitch;
            int x = 0;
            for (; x + 16 <= r.w; x += 16) {
                row[x] = row[x+1] = row[x+2] = row[x+3] = color;
                row[x+4] = row[x+5] = row[x+6] = row[x+7] = color;
                row[x+8] = row[x+9] = row[x+10] = row[x+11] = color;
                row[x+12] = row[x+13] = row[x+14] = row[x+15] = color;
            }
            for (; x < r.w; x++)
                row[x] = color;
        }
        return;
    }
    if (img->words == w * h) {
        const uint32_t *src = img->data + r.y * w + r.x;
        for (int y = 0; y < r.h; y++)
            memcpy(dst + y * pitch, src + y * w, r.w * sizeof(uint32_t));
        return;
    }
    unsigned end = 0, index = 0;
    uint32_t color = 0;
    for (int y = 0; y < r.h; y++) {
        unsigned at = (r.y + y) * w + r.x, limit = at + r.w;
        uint32_t *out = dst + y * pitch;
        while (at < limit) {
            while (at >= end) {
                color = img->data[index++];
                end += (color >> 24) + 1;
                color &= 0xffffff;
            }
            unsigned stop = MIN(limit, end);
            for (; at + 8 <= stop; at += 8, out += 8) {
                out[0] = out[1] = out[2] = out[3] = color;
                out[4] = out[5] = out[6] = out[7] = color;
            }
            for (; at < stop; at++)
                *out++ = color;
        }
    }
}

static void blit16(const image_t *img, unsigned w, unsigned h, rect_t r,
                   uint16_t *dst, unsigned pitch)
{
    if (img->words == 1) {
        uint16_t c16 = rgb565(img->data[0]);
        for (int y = 0; y < r.h; y++) {
            uint16_t *row = dst + y * pitch;
            for (int x = 0; x < r.w; x++)
                row[x] = c16;
        }
        return;
    }
    if (img->words == w * h) {
        const uint32_t *src = img->data + r.y * w + r.x;
        for (int y = 0; y < r.h; y++) {
            uint16_t *row = dst + y * pitch;
            const uint32_t *srow = src + y * w;
            for (int x = 0; x < r.w; x++)
                row[x] = rgb565(srow[x]);
        }
        return;
    }
    unsigned end = 0, index = 0;
    uint16_t c16 = 0;
    for (int y = 0; y < r.h; y++) {
        unsigned at = (r.y + y) * w + r.x, limit = at + r.w;
        uint16_t *out = dst + y * pitch;
        while (at < limit) {
            while (at >= end) {
                uint32_t run = img->data[index++];
                end += (run >> 24) + 1;
                c16 = rgb565(run & 0xffffffu);
            }
            unsigned stop = MIN(limit, end);
            for (; at < stop; at++)
                *out++ = c16;
        }
    }
}

/* Find a useful solid interior without reading back pixels. Extend each
 * horizontal run down while every published tile still matches. */
rect_t tiles_solid_area(const tile_surface_t *s)
{
    rect_t best = {0};
    for (unsigned y = 0; y < s->rows; y++) {
        for (unsigned x = 0; x < s->cols;) {
            const slot_t *row = &s->slots[y * s->cols];
            const image_t *img = row[x].front;
            if (!img || img->words != 1) {
                x++;
                continue;
            }
            unsigned right = x + 1;
            while (right < s->cols && row[right].front && row[right].front->words == 1 &&
                   row[right].front->data[0] == img->data[0])
                right++;
            unsigned bottom = y + 1;
            for (; bottom < s->rows; bottom++) {
                const slot_t *next = &s->slots[bottom * s->cols];
                unsigned i = x;
                while (i < right && next[i].front && next[i].front->words == 1 &&
                       next[i].front->data[0] == img->data[0])
                    i++;
                if (i != right)
                    break;
            }
            int w = MIN(right * TW, s->width) - x * TW;
            int h = MIN(bottom * TH, s->height) - y * TH;
            if (w * h > best.w * best.h)
                best = rect_make(x * TW, y * TH, w, h);
            x = right;
        }
    }
    return best;
}

static rect_t bounds(const tile_surface_t *s, unsigned x, unsigned y)
{
    return rect_make(x * TW, y * TH, MIN(TW, s->width - x * TW), MIN(TH, s->height - y * TH));
}

bool tiles_put_limited(tile_surface_t *s, const ciel_gui_tile_t *t, const uint32_t *pixels,
                       size_t limit)
{
    if (!s || !t || !pixels || !t->width || !t->height || t->width > TW || t->height > TH ||
        t->x >= s->width || t->y >= s->height || t->width > s->width - t->x ||
        t->height > s->height - t->y)
        return false;
    rect_t update = rect_make(t->x, t->y, t->width, t->height);
    for (unsigned y = t->y / TH; y * TH < t->y + t->height; y++)
        for (unsigned x = t->x / TW; x * TW < t->x + t->width; x++) {
            slot_t *slot = &s->slots[y * s->cols + x];
            rect_t b = bounds(s, x, y), r = rect_intersect(b, update);
            const uint32_t *src = pixels;
            uint32_t *patch = NULL;
            /* libui sends aligned tiles. Raw ABI clients may also update
             * arbitrary subrectangles, including across tile boundaries. */
            if (r.w != b.w || r.h != b.h || r.w != update.w || r.h != update.h) {
                patch = kcalloc(b.w * b.h, sizeof(uint32_t));
                if (!patch)
                    return false;
                image_t *prior = slot->next ? slot->next : slot->front;
                if (prior)
                    blit(prior, b.w, b.h, rect_make(0, 0, b.w, b.h), patch, b.w);
                for (int i = 0; i < r.h; i++)
                    memcpy(patch + (r.y - b.y + i) * b.w + (r.x - b.x),
                           pixels + (r.y - update.y + i) * update.w + (r.x - update.x),
                           r.w * sizeof(uint32_t));
                src = patch;
            }
            image_t *img = pack(src, b.w * b.h);
            kfree(patch);
            if (!img)
                return false;
            const image_t *prior = slot->next ? slot->next : slot->front;
            unsigned total = s->pending_words - (prior ? prior->words : 0) + img->words;
            bool unchanged = slot->front && bytes(slot->front) == bytes(img) &&
                             !memcmp(slot->front, img, bytes(img));
            if (total > MAX_WORDS ||
                (!unchanged && s->bytes - bytes(slot->next) + bytes(img) > limit)) {
                release(img);
                return false;
            }
            s->pending_words = total;
            s->bytes -= bytes(slot->next);
            release(slot->next);
            if (unchanged) {
                release(img);
                img = NULL;
            }
            slot->next = img;
            s->bytes += bytes(img);
        }
    return true;
}

unsigned tiles_commit(tile_surface_t *s, rect_t client, void (*damage)(rect_t))
{
    unsigned changed = 0;
    for (unsigned y = 0; y < s->rows; y++)
        for (unsigned x = 0; x < s->cols; x++) {
            slot_t *slot = &s->slots[y * s->cols + x];
            if (!slot->next)
                continue;
            changed++;
            s->bytes -= bytes(slot->front);
            release(slot->front);
            slot->front = slot->next;
            slot->next = NULL;
            if (damage) {
                rect_t r = bounds(s, x, y);
                r.x += client.x;
                r.y += client.y;
                damage(rect_intersect(r, client));
            }
        }
    s->front_words = s->pending_words;
    return changed;
}

typedef struct {
    const tile_surface_t *surface;
    const fb_info_t *fb;
    rect_t client, area;
    unsigned first;
} render_t;

/* Split at source tile boundaries. Ceiling projection keeps output rows
 * disjoint even for fractional scales and clipped RLE tiles. */
static void preview_row(const void *context, unsigned index)
{
    const render_t *job = context;
    const tile_surface_t *s = job->surface;
    const fb_info_t *fb = job->fb;
    rect_t client = job->client, area = job->area;
    unsigned ty = job->first + index;
    int y0 = client.y + (ty * TH * client.h + s->height - 1) / s->height;
    int y1 = client.y + (MIN((ty + 1) * TH, s->height) * client.h + s->height - 1) / s->height;
    if (y1 > area.y && y0 < area.y + area.h)
        for (unsigned tx = 0; tx < s->cols; tx++) {
            rect_t b = bounds(s, tx, ty);
            int x0 = client.x + (b.x * client.w + s->width - 1) / s->width;
            int x1 = client.x + ((b.x + b.w) * client.w + s->width - 1) / s->width;
            rect_t r = rect_intersect(area, rect_make(x0, y0, x1 - x0, y1 - y0));
            if (rect_empty(r))
                continue;
            image_t *img = s->slots[ty * s->cols + tx].front;
            unsigned end = 0, index = 0;
            uint32_t color = img ? img->data[0] : 0;
            int last = -1;
            uint32_t step_x = (uint32_t)((((uint64_t)s->width << 16) + (uint32_t)client.w - 1u) / (uint32_t)client.w);
            uint32_t fx0 = (uint32_t)(((uint64_t)(r.x - client.x) * s->width << 16) / (uint32_t)client.w);
            unsigned bx0 = (unsigned)b.x;
            unsigned bx_end = (unsigned)(b.x + b.w - 1);
            for (int y = r.y; y < r.y + r.h; y++) {
                size_t roff = fb_row_index(fb, y) * fb->width + r.x;
                int sy = (y - client.y) * s->height / client.h - b.y;
                if (sy == last && y > r.y) {
                    if (fb->buf_bpp == 16)
                        memcpy((uint16_t *)fb->back + roff, (uint16_t *)fb->back + roff - fb->width, r.w * sizeof(uint16_t));
                    else
                        memcpy(fb->back + roff, fb->back + roff - fb->width, r.w * sizeof(uint32_t));
                    continue;
                }
                last = sy;
                if (!img || img->words == 1) {
                    if (fb->buf_bpp == 16) {
                        uint16_t *dst16 = (uint16_t *)fb->back + roff;
                        uint16_t c16 = rgb565(color);
                        for (int x = 0; x < r.w; x++)
                            dst16[x] = c16;
                    } else {
                        uint32_t *dst = fb->back + roff;
                        for (int x = 0; x < r.w; x++)
                            dst[x] = color;
                    }
                    continue;
                }
                uint32_t fx = fx0;
                unsigned row_base = (unsigned)sy * (unsigned)b.w;
                if (fb->buf_bpp == 16) {
                    uint16_t *dst16 = (uint16_t *)fb->back + roff;
                    if (img->words == (unsigned)(b.w * b.h)) {
                        const uint32_t *srow = img->data + row_base;
                        for (int x = 0; x < r.w; x++, fx += step_x) {
                            unsigned sx = fx >> 16;
                            if (sx < bx0) sx = bx0;
                            else if (sx > bx_end) sx = bx_end;
                            dst16[x] = rgb565(srow[sx - bx0]);
                        }
                    } else {
                        for (int x = 0; x < r.w; x++, fx += step_x) {
                            unsigned sx = fx >> 16;
                            if (sx < bx0) sx = bx0;
                            else if (sx > bx_end) sx = bx_end;
                            unsigned at = row_base + (sx - bx0);
                            while (at >= end) {
                                unsigned run = img->data[index++];
                                color = run & 0xffffff;
                                end += (run >> 24) + 1;
                            }
                            dst16[x] = rgb565(color);
                        }
                    }
                } else {
                    uint32_t *dst = fb->back + roff;
                    if (img->words == (unsigned)(b.w * b.h)) {
                        const uint32_t *srow = img->data + row_base;
                        for (int x = 0; x < r.w; x++, fx += step_x) {
                            unsigned sx = fx >> 16;
                            if (sx < bx0) sx = bx0;
                            else if (sx > bx_end) sx = bx_end;
                            dst[x] = srow[sx - bx0];
                        }
                    } else {
                        for (int x = 0; x < r.w; x++, fx += step_x) {
                            unsigned sx = fx >> 16;
                            if (sx < bx0) sx = bx0;
                            else if (sx > bx_end) sx = bx_end;
                            unsigned at = row_base + (sx - bx0);
                            while (at >= end) {
                                unsigned run = img->data[index++];
                                color = run & 0xffffff;
                                end += (run >> 24) + 1;
                            }
                            dst[x] = color;
                        }
                    }
                }
            }
        }
}

static void draw_row(const void *context, unsigned index)
{
    const render_t *job = context;
    const tile_surface_t *s = job->surface;
    const fb_info_t *fb = job->fb;
    rect_t client = job->client, area = job->area;
    unsigned y = job->first + index;
    if (y < s->rows)
        for (unsigned x = (area.x - client.x) / TW; x < s->cols; x++) {
            const image_t *img = s->slots[y * s->cols + x].front;
            rect_t b = bounds(s, x, y);
            b.x += client.x;
            b.y += client.y;
            if (b.x >= area.x + area.w)
                break;
            rect_t r = rect_intersect(b, area);
            if (rect_empty(r))
                continue;
            size_t roff = fb_row_index(fb, r.y) * fb->width + r.x;
            if (!img) {
                if (fb->buf_bpp == 16) {
                    uint16_t *out16 = (uint16_t *)fb->back + roff;
                    for (int i = 0; i < r.h; i++)
                        memset(out16 + i * fb->width, 0, r.w * sizeof(uint16_t));
                } else {
                    uint32_t *out = fb->back + roff;
                    for (int i = 0; i < r.h; i++)
                        memset(out + i * fb->width, 0, r.w * sizeof(uint32_t));
                }
                continue;
            }
            r.x -= b.x;
            r.y -= b.y;
            if (fb->buf_bpp == 16)
                blit16(img, b.w, b.h, r, (uint16_t *)fb->back + roff, fb->width);
            else
                blit(img, b.w, b.h, r, fb->back + roff, fb->width);
        }
}

void tiles_draw(const tile_surface_t *s, rect_t client, rect_t clip, const fb_info_t *fb)
{
    rect_t area = rect_intersect(client, clip);
    if (rect_empty(area))
        return;
    unsigned first = (area.y - client.y) / TH;
    unsigned end = (area.y + area.h - client.y + TH - 1) / TH;
    render_t job = {s, fb, client, area, first};
    parallel_for(end - first, MIN(3, area.w * area.h / 131072), draw_row, &job);
}

void tiles_preview(const tile_surface_t *s, rect_t client, rect_t clip, const fb_info_t *fb)
{
    rect_t area = rect_intersect(client, clip);
    if (rect_empty(area))
        return;
    unsigned first = (area.y - client.y) * s->height / client.h / TH;
    unsigned last = (area.y + area.h - 1 - client.y) * s->height / client.h / TH;
    render_t job = {s, fb, client, area, first};
    parallel_for(last - first + 1, MIN(3, area.w * area.h / 65536), preview_row, &job);
}
