#include "document.h"
#include <ciel/api.h>
#include <jpeg.h>
#include <png.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

enum { MARGIN = 42, RIGHT = PAPER_W - MARGIN, BOTTOM = PAPER_H - MARGIN };

static void clear(layout_t *l)
{
    for (unsigned i = 0; i < l->count; i++)
        free(l->runs[i].pixels);
    free(l->runs);
    free(l->text);
    *l = (layout_t){0};
}

void document_close(document_t *doc)
{
    clear(&doc->layout);
    pdf_close(doc->pdf);
    if (doc->mapping)
        munmap(doc->mapping, doc->length);
    *doc = (document_t){0};
}

static int append(layout_t *l, run_t run, const char *text, unsigned n)
{
    if (l->count >= 8192 || n > 256 * 1024 - l->used)
        return -1;
    if (!(l->count % 128)) {
        void *p = realloc(l->runs, (l->count + 128) * sizeof(run_t));
        if (!p) return -1;
        l->runs = p;
    }
    if (n) {
        if (!l->used || (l->used - 1) / 4096 != (l->used + n - 1) / 4096) {
            void *p = realloc(l->text, (l->used + n + 4095) & ~4095u);
            if (!p) return -1;
            l->text = p;
        }
        memcpy(l->text + l->used, text, n);
        run.offset = l->used;
        run.size = n;
        l->used += n;
    }
    run.page = l->page;
    l->runs[l->count++] = run;
    return 0;
}

typedef struct {
    const uint8_t *data;
    unsigned left;
} source_t;

static int pull(void *ctx, void *dst, unsigned n)
{
    source_t *s = ctx;
    if (n > s->left) n = s->left;
    memcpy(dst, s->data, n);
    s->data += n;
    s->left -= n;
    return n;
}

static int pdf_item(void *ctx, const pdf_item_t *item)
{
    layout_t *l = ctx;
    run_t r = {.x = item->x, .y = item->y, .w = item->width, .h = item->height,
               .flags = item->flags, .color = item->color};
    if (item->type == PDF_TEXT)
        return append(l, r, item->data, item->bytes);
    if (item->type == PDF_RECT)
        return append(l, r, NULL, 0);
    unsigned w = item->image_width, h = item->image_height;
    unsigned capacity = 128 * 1024 - l->pixels;
    if (!capacity) goto missing;
    if (w && h && w <= 4096 && h <= 4096 && w * h < capacity)
        capacity = w * h;
    r.pixels = malloc(capacity * sizeof(uint32_t));
    if (!r.pixels) goto missing;
    if (item->type == PDF_JPEG) {
        source_t s = {item->data, item->bytes};
        if (jpeg_fit(pull, &s, r.pixels, capacity, 640, 800, &r.iw, &r.ih, item->bytes))
            goto missing;
    } else {
        r.iw = w;
        r.ih = h;
        while (r.iw * r.ih > capacity) {
            r.iw = (r.iw + 1) / 2;
            r.ih = (r.ih + 1) / 2;
        }
        for (unsigned y = 0; y < r.ih; y++)
            for (unsigned x = 0; x < r.iw; x++) {
                unsigned at = (y * h / r.ih) * w + x * w / r.iw;
                const uint8_t *rgb = item->data;
                uint32_t c = item->type == PDF_GRAY ? rgb[at] * 0x10101 :
                    rgb[3 * at] << 16 | rgb[3 * at + 1] << 8 | rgb[3 * at + 2];
                r.pixels[y * r.iw + x] = 0xff000000 | c;
            }
    }
    if (append(l, r, NULL, 0)) {
        free(r.pixels);
        return -1;
    }
    l->pixels += capacity;
    return 0;
missing:
    free(r.pixels);
    l->partial = true;
    return 0;
}

typedef struct {
    layout_t *layout;
    int x, y, height, align;
    unsigned first;
    bool paragraph;
    struct { char key[192]; unsigned index; } images[16];
    unsigned count;
} flow_t;

static int picture(void *ctx, const char *id, const void *data, unsigned bytes)
{
    flow_t *f = ctx;
    layout_t *l = f->layout;
    for (unsigned i = 0; i < f->count; i++) {
        if (strcmp(id, f->images[i].key)) continue;
        run_t *r = &l->runs[f->images[i].index];
        if (r->pixels || l->pixels >= 128 * 1024 || bytes < 8) continue;
        unsigned cap = 128 * 1024 - l->pixels;
        if (cap > 65536) cap = 65536;
        uint32_t *buf = malloc(cap * sizeof(*buf));
        if (!buf) return -1;
        source_t s = {data, bytes};
        int rc = !memcmp(data, "\x89PNG\r\n\x1a\n", 8) ?
            png_fit(pull, &s, buf, cap, RIGHT - MARGIN, 156, &r->iw, &r->ih, bytes) :
            jpeg_fit(pull, &s, buf, cap, RIGHT - MARGIN, 156, &r->iw, &r->ih, bytes);
        if (rc) {
            free(buf);
            continue;
        }
        r->pixels = buf;
        r->w = r->iw;
        r->h = r->ih;
        r->x = (PAPER_W - r->w) / 2;
        r->size = 0;
        l->pixels += cap;
    }
    return 0;
}

static void newline(flow_t *f, int gap)
{
    layout_t *l = f->layout;
    int dx = RIGHT - f->x;
    if (f->align == OFFICE_CENTER) dx /= 2;
    if (dx > 0 && f->align)
        for (unsigned i = f->first; i < l->count; i++)
            l->runs[i].x += dx;
    f->first = l->count;
    f->x = MARGIN;
    f->y += (f->height ? f->height : 14) + 4 + gap;
    f->height = 0;
}

static int office_item(void *ctx, unsigned type, office_style_t s, const char *text, unsigned n)
{
    flow_t *f = ctx;
    layout_t *l = f->layout;
    if (l->page >= 2048) return -1;
    if (type == OFFICE_PAGE) {
        newline(f, 0);
        l->page++;
        f->y = MARGIN;
        f->paragraph = true;
    } else if (type == OFFICE_BREAK || type == OFFICE_PARAGRAPH) {
        if (f->y != MARGIN || f->height)
            newline(f, type == OFFICE_PARAGRAPH ? 7 : 0);
        f->paragraph = type == OFFICE_PARAGRAPH;
    } else if (type == OFFICE_TAB)
        f->x = MARGIN + ((f->x - MARGIN) / 108 + 1) * 108;
    else if (type == OFFICE_IMAGE) {
        if (f->height) newline(f, 0);
        if (f->y + 156 > BOTTOM) {
            l->page++;
            f->y = MARGIN;
        }
        if (n < sizeof(f->images[0].key) && f->count < 16) {
            memcpy(f->images[f->count].key, text, n);
            f->images[f->count++].index = l->count;
        } else l->partial = true;
        run_t r = {.x = MARGIN, .y = f->y, .h = 14, .w = 47, .color = 0x687890};
        if (append(l, r, "[Image]", 7)) return -1;
        f->y += 164;
        f->first = l->count;
    } else {
        int size = (s.points * 7 + 3) / 6;
        while (n) {
            if (f->x >= RIGHT) newline(f, 0);
            unsigned take;
            int width = reader_fit(text, n, size, s.flags & OFFICE_BOLD, false,
                                   RIGHT - f->x, &take);
            if (take < n && text[take] != ' ') {
                unsigned cut = take;
                while (cut && text[cut - 1] != ' ') cut--;
                if (!cut && f->x > MARGIN) {
                    newline(f, 0);
                    continue;
                }
                if (cut)
                    width = reader_fit(text, cut, size, s.flags & OFFICE_BOLD, false, PAPER_W, &take);
            }
            if (!take) return -1;
            if (f->y + size > BOTTOM) {
                for (unsigned i = f->first; i < l->count; i++) {
                    l->runs[i].page++;
                    l->runs[i].y = MARGIN;
                }
                l->page++;
                f->y = MARGIN;
            }
            if (f->paragraph && (s.flags & OFFICE_BULLET)) {
                run_t b = {.x = MARGIN + 1, .y = f->y, .h = size, .w = 9, .color = s.color};
                if (append(l, b, "\xe2\x80\xa2", 3)) return -1;
                f->x += 16;
            }
            f->paragraph = false;
            f->align = s.align;
            run_t r = {.x = f->x, .y = f->y, .w = (width + 32) / 64, .h = size,
                       .color = s.color, .flags = s.flags};
            if (append(l, r, text, take)) return -1;
            f->x += r.w;
            if (size > f->height) f->height = size;
            text += take;
            n -= take;
            if (n) {
                newline(f, 0);
                while (n && *text == ' ') { text++; n--; }
            }
        }
    }
    return 0;
}

const char *document_page(document_t *doc, unsigned index)
{
    if (index >= doc->pages) return "No such page";
    if (doc->pdf) {
        layout_t next = {.page = index};
        int rc = pdf_render(doc->pdf, index, &next.width, &next.height, pdf_item, &next);
        if (rc < 0 || (rc == PDF_PARTIAL && !next.count)) {
            clear(&next);
            return rc == PDF_LIMIT || rc == PDF_ABORT ? "Page exceeds the memory limit" :
                                                       "Unsupported or damaged PDF page";
        }
        next.partial |= rc == PDF_PARTIAL;
        clear(&doc->layout);
        doc->layout = next;
    } else
        doc->layout.page = index;
    return NULL;
}

const char *document_open(document_t *doc, const char *path)
{
    int fd = ciel_open(path);
    if (fd < 0) return "Cannot open file";
    document_t next = {0};
    const char *error = NULL;
    char magic[5];
    if (ciel_read(fd, magic, sizeof(magic)) == sizeof(magic) && !memcmp(magic, "%PDF-", 5)) {
        uint64_t bytes;
        if (ciel_file_size(fd, &bytes) || bytes > 32 * 1024 * 1024)
            error = "PDF too large";
        else {
            next.length = bytes;
            void *data = mmap(NULL, bytes, PROT_READ, MAP_PRIVATE, fd, 0);
            if (data == MAP_FAILED)
                error = "Cannot map PDF";
            else {
                next.mapping = data;
                int rc = pdf_open(&next.pdf, data, bytes);
                if (rc)
                    error = rc == PDF_ENCRYPTED ? "Encrypted PDF not supported" :
                            rc == PDF_LIMIT ? "PDF exceeds the memory limit" : "Invalid PDF";
                else {
                    next.pages = pdf_pages(next.pdf);
                    error = document_page(&next, 0);
                }
            }
        }
    } else {
        layout_t *l = &next.layout;
        l->width = PAPER_W;
        l->height = PAPER_H;
        flow_t flow = {.layout = l, .x = MARGIN, .y = MARGIN, .paragraph = true};
        next.format = office_read(fd, office_item, &flow);
        if (next.format < 0 || !l->count)
            error = "Cannot read document. Choose a PDF, DOCX or ODT file.";
        else {
            if (flow.count) {
                if (office_pictures(fd, picture, &flow)) l->partial = true;
                for (unsigned i = 0; i < flow.count; i++)
                    if (!l->runs[flow.images[i].index].pixels) l->partial = true;
            }
            next.pages = l->page + 1;
            l->page = 0;
        }
    }
    ciel_close(fd);
    if (error)
        document_close(&next);
    else {
        document_close(doc);
        *doc = next;
    }
    return error;
}
