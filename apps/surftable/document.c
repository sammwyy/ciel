#include "browser.h"
#include <ciel/media.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <ctype.h>
#include <html.h>
#include <stdlib.h>
#include <sys/mman.h>

enum { DEPTH = 40, SHEET_BYTES = 24 * 1024, IMAGE_W = 160, IMAGE_H = 96 };

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

static int image_read(void *context, void *dst, unsigned size)
{
    html_span_t *s = context;
    if (size > s->size)
        size = s->size;
    memcpy(dst, s->data, size);
    s->size -= size;
    s->data += size;
    return size;
}

static void load_picture(page_t *p, const html_token_t *t)
{
    char ref[URL_SIZE];
    resource_t r;
    picture_t *im = &p->images[p->image_count++];
    if (!html_attribute(t, "src", ref, sizeof(ref)) ||
        !subresource(&r, p->source.url, ref, PAGE_BYTES))
        return;
    html_span_t stream = {r.data, r.size};
    im->pixels = malloc(IMAGE_W * IMAGE_H * sizeof(uint32_t));
    if (im->pixels && ciel_image_fit_stream(image_read, &stream, im->pixels, IMAGE_W, IMAGE_H,
                                             &im->width, &im->height)) {
        free(im->pixels);
        im->pixels = NULL;
    }
    free(r.data);
}

/* Gather styles before layout, including those following their targets.
 * Painting and resizing never perform file or network I/O. */
static void resources(page_t *p)
{
    const char *cursor = p->source.data;
    html_token_t t;
    unsigned sheets = 0;
    while (html_next(&cursor, &t)) {
        if (t.kind == HTML_RAW && !strcmp(t.tag, "title"))
            html_decode(t.text, p->title, sizeof(p->title));
        else if (t.kind == HTML_RAW && !strcmp(t.tag, "style")) {
            if (t.text.size > SHEET_BYTES) {
                p->partial = true;
                continue;
            }
            memcpy(p->text, t.text.data, t.text.size);
            p->text[t.text.size] = 0;
            if (!css_parse(&p->sheet, p->text))
                p->partial = true;
        } else if (t.kind == HTML_START && !strcmp(t.tag, "link")) {
            char ref[URL_SIZE], rel[32];
            if (!html_attribute(&t, "rel", rel, sizeof(rel)) ||
                !html_attribute(&t, "href", ref, sizeof(ref)))
                continue;
            for (char *s = rel; *s; s++)
                *s = tolower(*s);
            if (strcmp(rel, "stylesheet"))
                continue;
            resource_t r;
            if (sheets++ < 3 && subresource(&r, p->source.url, ref, SHEET_BYTES)) {
                if (!css_parse(&p->sheet, r.data))
                    p->partial = true;
                free(r.data);
            } else
                p->partial = true;
        } else if (t.kind == HTML_START && !strcmp(t.tag, "img") && p->image_count < MAX_IMAGES)
            load_picture(p, &t);
    }
}

page_t *page_open(const char *url, const char **error)
{
    /* Reserve the maximum layout, touching only pages used by this document. */
    page_t *p = mmap(NULL, sizeof(*p), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        *error = "Not enough memory for a page";
        return NULL;
    }
    if (!resource_load(&p->source, url, PAGE_BYTES, true)) {
        *error = p->source.error;
        page_close(p);
        return NULL;
    }
    if (memchr(p->source.data, 0, p->source.size)) {
        *error = "Not a text document";
        page_close(p);
        return NULL;
    }
    p->sheet = (css_sheet_t){p->rules, sizeof(p->rules) / sizeof(*p->rules), 0};
    if (!p->source.plain)
        resources(p);
    return p;
}

void page_close(page_t *p)
{
    if (!p)
        return;
    for (unsigned i = 0; i < p->image_count; i++)
        free(p->images[i].pixels);
    free(p->source.data);
    munmap(p, sizeof(*p));
}

typedef struct {
    char tag[32], id[64], classes[96];
    css_style_t style;
    const char *link;
    int left, right, pad, margin, number;
    box_t *fill;
} frame_t;

typedef struct {
    page_t *page;
    frame_t frames[DEPTH];
    css_element_t path[DEPTH];
    int depth, x, y, line_height, align;
    unsigned first, image;
    bool space;
} layout_t;

static box_t *box(layout_t *l, int x, int y, int w, int h, uint32_t color)
{
    page_t *p = l->page;
    if (p->count == sizeof(p->boxes) / sizeof(*p->boxes)) {
        p->limited = true;
        return NULL;
    }
    box_t *b = &p->boxes[p->count++];
    *b = (box_t){.x = x, .y = y, .w = w, .h = h, .color = color};
    return b;
}

static const char *store(page_t *p, const char *s)
{
    unsigned n = strlen(s) + 1;
    if (n > sizeof(p->text) - p->used) {
        p->limited = true;
        return NULL;
    }
    char *result = p->text + p->used;
    memcpy(result, s, n);
    p->used += n;
    return result;
}

static void newline(layout_t *l, int height)
{
    frame_t *f = &l->frames[l->depth];
    int spare = maximum(0, f->right - l->x);
    int dx = l->align == CSS_CENTER ? spare / 2 : l->align == CSS_RIGHT ? spare : 0;
    for (unsigned i = l->first; i < l->page->count; i++) {
        box_t *b = &l->page->boxes[i];
        b->x += dx;
        b->y += (l->line_height - b->h) / 2;
    }
    l->first = l->page->count;
    l->x = f->left;
    if (height || l->line_height)
        l->y += maximum(height, l->line_height) + 4;
    l->line_height = 0;
    l->space = false;
}

static void word(layout_t *l, const char *s, unsigned bytes)
{
    frame_t *f = &l->frames[l->depth];
    css_style_t style = f->style;
    int size = minimum(36, maximum(12, style.size)), cell = size / 2;
    unsigned cells = ciel_utf8_cells(s, bytes);
    if (l->space && l->line_height)
        l->x += cell;
    l->space = false;
    if (l->x > f->left && l->x + (int)cells * cell > f->right)
        newline(l, 0);
    while (cells && !l->page->limited) {
        int fit = minimum(cells, maximum(1, (f->right - l->x) / cell));
        int width = fit * cell;
        if (style.display == CSS_INLINE && style.background != CSS_TRANSPARENT)
            box(l, l->x, l->y, width, size, style.background);
        box_t *b = box(l, l->x, l->y, width, size, style.color);
        if (!b)
            return;
        b->text = s;
        b->size = size;
        b->bold = style.bold;
        b->italic = style.italic;
        b->underline = style.underline;
        b->link = f->link;
        l->align = style.align;
        l->line_height = maximum(l->line_height, size);
        l->x += width;
        cells -= fit;
        if (cells) {
            unsigned skip = ciel_utf8_offset(s, bytes, fit);
            s += skip;
            bytes -= skip;
            newline(l, 0);
        }
    }
}

static void text(layout_t *l, html_span_t span)
{
    page_t *p = l->page;
    frame_t *f = &l->frames[l->depth];
    if (f->style.display == CSS_NONE)
        return;
    char *s = p->text + p->used;
    if (p->source.plain)
        strcpy(s, p->source.data);
    else if (!html_decode(span, s, sizeof(p->text) - p->used)) {
        p->limited = true;
        return;
    }
    p->used += strlen(s) + 1;
    while (*s && !p->limited) {
        if (isspace(*s)) {
            char c = *s++;
            if (!f->style.pre)
                l->space = true;
            else if (c == '\n')
                newline(l, 16);
            else if (c != '\r')
                l->x += c == '\t' ? 32 : 8;
            continue;
        }
        char *start = s;
        while (*s && !isspace(*s))
            s++;
        word(l, start, s - start);
    }
}

static void defaults(css_style_t *s, const char *tag)
{
    static const char *const blocks[] = {"body", "main", "header", "footer", "section", "article",
        "aside", "nav", "div", "address", "ul", "ol", "li", "table", "tr", "figure", "figcaption",
        "dl", "dt", "dd", "details", "summary", "center", "hr", NULL};
    for (int i = 0; blocks[i]; i++)
        if (!strcmp(tag, blocks[i]))
            s->display = CSS_BLOCK;
    if (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2]) {
        s->size = tag[1] == '1' ? 28 : tag[1] == '2' ? 22 : 18;
        s->bold = true;
        s->margin = 8;
        s->display = CSS_BLOCK;
    } else if (!strcmp(tag, "p") || !strcmp(tag, "blockquote") || !strcmp(tag, "pre")) {
        s->margin = 6;
        s->display = CSS_BLOCK;
        if (!strcmp(tag, "pre"))
            s->pre = true;
    } else if (!strcmp(tag, "strong") || !strcmp(tag, "b") || !strcmp(tag, "th"))
        s->bold = true;
    else if (!strcmp(tag, "i") || !strcmp(tag, "em"))
        s->italic = true;
    else if (!strcmp(tag, "u"))
        s->underline = true;
    else if (!strcmp(tag, "center"))
        s->align = CSS_CENTER;
    else if (!strcmp(tag, "ul") || !strcmp(tag, "ol"))
        s->padding = 8;
    else if (!strcmp(tag, "code") || !strcmp(tag, "mark"))
        s->background = !strcmp(tag, "mark") ? 0xffed94 : 0xeaf0f5;
}

static void pop(layout_t *l)
{
    frame_t *f = &l->frames[l->depth];
    if (f->style.display == CSS_BLOCK) {
        newline(l, 0);
        l->y += f->pad;
        if (f->fill)
            f->fill->h = l->y - f->fill->y;
        l->y += f->margin;
        l->x = f[-1].left;
    }
    l->depth--;
}

static void close_tag(layout_t *l, const char *tag)
{
    int d = l->depth;
    while (d && strcmp(l->frames[d].tag, tag))
        d--;
    if (d)
        while (l->depth >= d)
            pop(l);
}

static void picture(layout_t *l, const html_token_t *t, unsigned index)
{
    frame_t *f = &l->frames[l->depth];
    picture_t *im = index < l->page->image_count ? &l->page->images[index] : NULL;
    if (!im || !im->pixels) {
        char alt[160];
        if (!html_attribute(t, "alt", alt, sizeof(alt)))
            strcpy(alt, "[image]");
        const char *s = store(l->page, alt);
        if (s)
            word(l, s, strlen(s));
        return;
    }
    int w = minimum(im->width, maximum(1, f->right - f->left));
    int h = maximum(1, im->height * w / im->width);
    if (l->space && l->line_height)
        l->x += 8;
    l->space = false;
    if (l->x + w > f->right)
        newline(l, 0);
    box_t *b = box(l, l->x, l->y, w, h, 0);
    if (b) {
        b->image = im;
        b->link = f->link;
        l->align = f->style.align;
        l->x += w;
        l->line_height = maximum(l->line_height, h);
    }
}

static void start_tag(layout_t *l, const html_token_t *t)
{
    const char *tag = t->tag;
    page_t *p = l->page;
    unsigned index = l->image;
    if (!strcmp(tag, "img"))
        l->image++;
    if (!strcmp(tag, "body"))
        close_tag(l, "head");
    if (!strcmp(tag, "li") || !strcmp(tag, "p")) {
        for (int i = l->depth; i; i--) {
            const char *name = l->frames[i].tag;
            if (!strcmp(name, "ul") || !strcmp(name, "ol"))
                break;
            if (!strcmp(name, tag)) {
                close_tag(l, tag);
                break;
            }
        }
    }
    if (l->depth + 1 == DEPTH) {
        p->limited = true;
        return;
    }
    frame_t *parent = &l->frames[l->depth], *f = parent + 1;
    *f = (frame_t){.left = parent->left, .right = parent->right, .link = parent->link,
                   .style = parent->style};
    css_style_t *s = &f->style;
    strcpy(f->tag, tag);
    html_attribute(t, "id", f->id, sizeof(f->id));
    html_attribute(t, "class", f->classes, sizeof(f->classes));
    l->path[l->depth] = (css_element_t){f->tag, f->id, f->classes};
    s->display = CSS_INLINE;
    s->margin = s->padding = 0;
    s->background = CSS_TRANSPARENT;
    defaults(s, tag);
    char attr[URL_SIZE];
    if (!strcmp(tag, "a") && html_attribute(t, "href", attr, sizeof(attr)) && *attr) {
        f->link = store(p, attr);
        s->color = 0x144ca6;
        s->underline = true;
    }
    html_attribute(t, "style", attr, sizeof(attr));
    css_apply(&p->sheet, l->path, l->depth + 1, attr, s);
    if (parent->style.display == CSS_NONE || !strcmp(tag, "head") || !strcmp(tag, "template") ||
        !strcmp(tag, "iframe") || html_attribute(t, "hidden", attr, sizeof(attr)))
        s->display = CSS_NONE;
    if (s->display != CSS_NONE && *f->id && p->targets < sizeof(p->anchors) / sizeof(*p->anchors)) {
        const char *id = store(p, f->id);
        if (id) {
            p->anchors[p->targets].id = id;
            p->anchors[p->targets++].y = l->y;
        }
    }
    if (s->display == CSS_BLOCK) {
        newline(l, 0);
        int room = maximum(0, (parent->right - parent->left - 32) / 2);
        f->margin = minimum(room, s->margin);
        f->pad = minimum(room - f->margin, s->padding);
        l->y += f->margin;
        if (s->background != CSS_TRANSPARENT) {
            if (!strcmp(tag, "body"))
                p->background = s->background;
            f->fill = box(l, f->left + f->margin, l->y,
                          f->right - f->left - 2 * f->margin, 0, s->background);
            l->first = p->count;
        }
        l->y += f->pad;
        f->left += f->pad + f->margin;
        f->right -= f->pad + f->margin;
        l->x = f->left;
    }
    l->depth++;
    if (s->display != CSS_NONE) {
        if (!strcmp(tag, "br"))
            newline(l, 16);
        else if (!strcmp(tag, "hr")) {
            box(l, f->left, l->y + 6, f->right - f->left, 1, s->color);
            l->first = p->count;
            l->y += 13;
        } else if (!strcmp(tag, "li")) {
            char marker[14] = "-";
            if (!strcmp(parent->tag, "ol")) {
                ciel_u32(marker, ++parent->number);
                strcat(marker, ".");
            }
            const char *label = store(p, marker);
            if (label)
                word(l, label, strlen(label));
            l->space = true;
        } else if (!strcmp(tag, "td") || !strcmp(tag, "th"))
            l->space = true;
        else if (!strcmp(tag, "img"))
            picture(l, t, index);
    }
    if (t->empty)
        pop(l);
}

void page_layout(page_t *p, int width)
{
    if (width == p->width)
        return;
    p->width = width;
    p->background = 0xffffff;
    p->limited = false;
    p->count = p->used = p->targets = 0;
    layout_t l = {.page = p, .x = 10, .y = 10};
    l.frames[0] = (frame_t){.left = 10, .right = maximum(30, width - 10),
        .style = {.color = 0x202831, .background = CSS_TRANSPARENT, .size = 16, .pre = p->source.plain}};
    const char *cursor = p->source.data;
    if (p->source.plain)
        text(&l, (html_span_t){cursor, p->source.size});
    else {
        html_token_t t;
        while (!p->limited && html_next(&cursor, &t)) {
            if (t.kind == HTML_START)
                start_tag(&l, &t);
            else if (t.kind == HTML_END)
                close_tag(&l, t.tag);
            else if (t.kind == HTML_TEXT)
                text(&l, t.text);
        }
    }
    while (l.depth)
        pop(&l);
    newline(&l, 0);
    p->height = l.y + 10;
}

static void glyphs(ciel_canvas_t *c, const box_t *b, int y, uint32_t color)
{
    if (b->size == 16 && !b->italic) {
        ciel_canvas_text(c, b->x, y, b->w, b->text, color);
        if (b->bold)
            ciel_canvas_text(c, b->x + 1, y, b->w, b->text, color);
        return;
    }
    int cell = b->size / 2, x = b->x;
    ciel_cluster_t cluster = {0};
    for (const char *s = b->text; *s && x < b->x + b->w;) {
        uint32_t ch;
        s += ciel_utf8_decode(s, 4, &ch);
        if (!ciel_cluster_feed(&cluster, ch))
            continue;
        const uint8_t *glyph = font_glyph(c->font, ch);
        for (int row = maximum(0, c->ty - y); row < minimum(b->h, c->ty + c->height - y); row++) {
            int skew = b->italic ? (b->h - row) / 5 : 0;
            unsigned bits = glyph[row * 16 / b->h];
            int left = x + skew - c->tx;
            for (int col = maximum(0, -left); col < minimum(cell, c->width - left); col++)
                if ((bits & (128 >> (col * 8 / cell))) ||
                    (b->bold && col && (bits & (128 >> ((col - 1) * 8 / cell)))))
                    c->tile[(y + row - c->ty) * c->width + left + col] = color;
        }
        x += cell;
    }
}

void page_draw(const page_t *p, ciel_canvas_t *c, int scroll, const char *focus)
{
    ciel_canvas_fill(c, 0, 0, p->width, c->surface_height, p->background);
    for (unsigned i = 0; i < p->count; i++) {
        const box_t *b = &p->boxes[i];
        int y = BAR + b->y - scroll;
        if (y + b->h <= c->ty || y >= c->ty + c->height ||
            b->x + b->w + 6 <= c->tx || b->x >= c->tx + c->width)
            continue;
        bool selected = focus && b->link == focus;
        if (b->image) {
            const picture_t *im = b->image;
            ciel_canvas_image(c, b->x, y, b->w, b->h, im->pixels, im->width, im->height);
            if (selected)
                ciel_canvas_frame(c, b->x, y, b->w, b->h, c->theme->accent);
        } else if (!b->text)
            ciel_canvas_fill(c, b->x, y, b->w, b->h, b->color);
        else if (b->color != CSS_TRANSPARENT) {
            if (selected)
                ciel_canvas_fill(c, b->x, y, b->w, b->h, c->theme->selection);
            uint32_t color = selected ? c->theme->accent_text : b->color;
            glyphs(c, b, y, color);
            if (b->underline)
                ciel_canvas_fill(c, b->x, y + b->h - 1, b->w, 1, color);
        }
    }
}
