#include "browser.h"
#include <ciel/string.h>
#include <ciel/text.h>
#include <ctype.h>
#include <html.h>
#include <stdlib.h>
#include <sys/mman.h>

enum { DEPTH = 64, SHEET_BYTES = 256 * 1024 };

static int minimum(int a, int b) { return a < b ? a : b; }
static int maximum(int a, int b) { return a > b ? a : b; }

static uint32_t mix(uint32_t from, uint32_t to, unsigned t)
{
    uint32_t rb = (from & 0xff00ff) * (256 - t) + (to & 0xff00ff) * t;
    uint32_t g = (from & 0xff00) * (256 - t) + (to & 0xff00) * t;
    return ((rb >> 8) & 0xff00ff) | ((g >> 8) & 0xff00);
}

static uint32_t over(uint32_t color, uint32_t base)
{
    return color == CSS_TRANSPARENT ? color : mix(color, base, color >> 24);
}

typedef struct { page_t *page; const char *base; } origin_t;

static unsigned image_id(void *ctx, const char *ref)
{
    origin_t *origin = ctx;
    page_t *p = origin->page;
    char url[URL_SIZE];
    if (!subresource(origin->base, ref, url))
        return 0;
    for (unsigned i = 0; i < p->image_count; i++)
        if (!strcmp(p->image_urls[i], url))
            return i + 1;
    if (p->image_count == MAX_IMAGES || !(p->image_urls[p->image_count] = strdup(url)))
        return 0;
    p->image_queue[p->image_count] = p->image_count;
    return ++p->image_count;
}

static void stylesheet(page_t *p, html_span_t span, const char *base)
{
    if (span.size > SHEET_BYTES) {
        p->partial = true;
        return;
    }
    char *css = malloc(span.size + 1);
    if (!css) {
        p->partial = true;
        return;
    }
    memcpy(css, span.data, span.size);
    css[span.size] = 0;
    if (!css_parse_images(&p->sheet, css, image_id, &(origin_t){p, base}))
        p->partial = true;
    free(css);
}

static void add_media(page_t *p, const html_token_t *tag, const char *cursor)
{
    char ref[URL_SIZE], url[URL_SIZE];
    html_token_t child;
    if (!html_attribute(tag, "src", ref, sizeof(ref)) || !*ref) {
        unsigned n = 0;
        while (n++ < 32 && html_next(&cursor, &child)) {
            if (child.kind == HTML_END && !strcmp(child.tag, tag->tag))
                break;
            if (child.kind == HTML_START && !strcmp(child.tag, "source") &&
                html_attribute(&child, "src", ref, sizeof(ref)) && *ref)
                break;
        }
    }
    if (!subresource(p->source.url, ref, url))
        return;
    media_t *m = calloc(1, sizeof(*m));
    if (!m || !(m->url = strdup(url))) {
        free(m);
        return;
    }
    m->tag = tag->attributes.data;
    m->video = !strcmp(tag->tag, "video");
    if (m->video && html_attribute(tag, "poster", ref, sizeof(ref)))
        m->poster = image_id(&(origin_t){p, p->source.url}, ref);
    m->next = p->media;
    p->media = m;
}

/* Apply sheets in document order, not response order. The first pass can
 * already show the page using embedded styles while the loader works. */
static void resources(page_t *p, bool collect)
{
    const char *cursor = p->source.data;
    html_token_t t;
    unsigned sheets = 0, media = 0;
    p->sheet.count = 0;
    while (html_next(&cursor, &t)) {
        if (t.kind == HTML_RAW && !strcmp(t.tag, "script"))
            p->scripts = true;
        else if (t.kind == HTML_RAW && !strcmp(t.tag, "title"))
            html_decode(t.text, p->title, sizeof(p->title));
        else if (t.kind == HTML_RAW && !strcmp(t.tag, "style"))
            stylesheet(p, t.text, p->source.url);
        else if (t.kind == HTML_START && !strcmp(t.tag, "link") && sheets < MAX_SHEETS) {
            char ref[URL_SIZE], url[URL_SIZE], rel[32];
            if (!html_attribute(&t, "rel", rel, sizeof(rel)) ||
                !html_attribute(&t, "href", ref, sizeof(ref)))
                continue;
            for (char *s = rel; *s; s++)
                *s = tolower(*s);
            if (strcmp(rel, "stylesheet") || !subresource(p->source.url, ref, url))
                continue;
            resource_t *r = &p->sheets[sheets].data;
            if (collect)
                p->sheets[sheets].url = strdup(url);
            else if (r->data)
                stylesheet(p, (html_span_t){r->data, r->size}, r->url);
            sheets++;
        } else if (collect && t.kind == HTML_START &&
                   (!strcmp(t.tag, "video") || !strcmp(t.tag, "audio"))) {
            if (media++ < 16)
                add_media(p, &t, cursor);
        } else if (collect && t.kind == HTML_START && !strcmp(t.tag, "img") && p->inline_count < MAX_IMAGES) {
            char ref[URL_SIZE];
            if (html_attribute(&t, "src", ref, sizeof(ref))) {
                char url[URL_SIZE];
                unsigned id = image_id(&(origin_t){p, p->source.url}, ref);
                p->inline_images[p->inline_count] = id;
                if (!id && !strncmp(p->source.url, "https://", 8) &&
                    resolve(p->source.url, ref, url) && !strncmp(url, "https://", 8)) {
                    url[strcspn(url, "#")] = 0;
                    p->external[p->inline_count] = strdup(url);
                }
            }
            p->inline_count++;
        }
    }
    p->styles = sheets;
    p->ordered = false;
    for (unsigned i = 0; i < p->sheet.count; i++)
        if (p->rules[i].values.order)
            p->ordered = true;
}

void page_asset(page_t *p, resource_t *r)
{
    if (p->loaded < p->styles) {
        if (r)
            p->sheets[p->loaded].data = *r;
        else
            p->partial = true;
        if (++p->loaded == p->styles) {
            resources(p, false);
            for (unsigned i = 0; i < p->styles; i++)
                release(&p->sheets[i].data);
            p->width = 0;
        }
    } else if (p->pictures < p->image_count) {
        if (r) {
            picture_load(&p->images[p->image_queue[p->pictures]], r, &p->image_budget);
            release(r);
            p->width = 0;
        }
        p->pictures++;
    }
}

/* The small built-in portal assets need no loader process or staged copy.
 * Resolve them before the initial layout, including links into help sections. */
static void portal_assets(page_t *p)
{
    while (p->loaded < p->styles || p->pictures < p->image_count) {
        const char *path = p->loaded < p->styles ? p->sheets[p->loaded].url :
                           p->image_urls[p->image_queue[p->pictures]];
        resource_t asset = {.fd = path ? ciel_open(path) : -1, .bundled = true};
        uint64_t bytes;
        if (asset.fd >= 0 && !ciel_file_size(asset.fd, &bytes) && bytes && bytes <= 16384) {
            char *data = mmap(NULL, bytes, PROT_READ, MAP_PRIVATE, asset.fd, 0);
            if (data != MAP_FAILED) {
                asset.data = data;
                asset.size = bytes;
                strcpy(asset.url, path);
                page_asset(p, &asset);
                continue;
            }
        }
        release(&asset);
        page_asset(p, NULL);
    }
}

bool page_next_asset(page_t *p, transfer_t *transfer)
{
    while (p->loaded < p->styles || p->pictures < p->image_count) {
        bool css = p->loaded < p->styles;
        const char *url = css ? p->sheets[p->loaded].url : p->image_urls[p->image_queue[p->pictures]];
        if (url && load_start(transfer, url, NULL, css ? SHEET_BYTES : 1024 * 1024, LOAD_ASSET))
            return true;
        page_asset(p, NULL);
    }
    return false;
}

bool page_load_image(page_t *p, transfer_t *transfer, const char *url)
{
    if (!p || p->image_count == MAX_IMAGES)
        return false;
    for (unsigned i = 0; i < p->inline_count; i++) {
        if (!p->external[i] || strcmp(p->external[i], url))
            continue;
        /* Keep asset IDs stable and finish the in-flight response first. */
        unsigned at = p->pictures;
        if (transfer->pid && p->loaded == p->styles && at < p->image_count)
            at++;
        memmove(p->image_queue + at + 1, p->image_queue + at, p->image_count - at);
        p->image_queue[at] = p->image_count;
        p->image_urls[p->image_count] = p->external[i];
        p->external[i] = NULL;
        p->inline_images[i] = ++p->image_count;
        return transfer->pid || page_next_asset(p, transfer);
    }
    return false;
}

page_t *page_open(resource_t *source, const char **error)
{
    /* Reserve the maximum layout, touching only pages used by this document. */
    page_t *p = mmap(NULL, sizeof(*p), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED) {
        *error = "Not enough memory for a page";
        return NULL;
    }
    p->source = *source;
    p->image_budget = 1536 * 1024;
    source->data = NULL;
    source->fd = -1;
    if (memchr(p->source.data, 0, p->source.size)) {
        *error = "Not a text document";
        page_close(p);
        return NULL;
    }
    p->sheet = (css_sheet_t){p->rules, sizeof(p->rules) / sizeof(*p->rules), 0};
    if (!p->source.plain) {
        resources(p, true);
        if (!strcmp(p->source.url, "about:home") || !strcmp(p->source.url, "about:help"))
            portal_assets(p);
        forms_collect(p);
    }
    return p;
}

void page_close(page_t *p)
{
    if (!p)
        return;
    forms_close(p);
    while (p->media) {
        media_t *m = p->media;
        p->media = m->next;
        player_close(m);
        free(m->url);
        free(m);
    }
    for (unsigned i = 0; i < p->styles; i++) {
        free(p->sheets[i].url);
        release(&p->sheets[i].data);
    }
    for (unsigned i = 0; i < p->inline_count; i++)
        free(p->external[i]);
    for (unsigned i = 0; i < p->image_count; i++) {
        free(p->image_urls[i]);
        free(p->images[i].pixels);
        free(p->images[i].indices);
    }
    release(&p->source);
    munmap(p, sizeof(*p));
}

enum { TRACKS = 12 };
typedef struct {
    const char *begin, *end;
    unsigned image;
    int order;
} item_t;

typedef struct {
    int x[TRACKS], width[TRACKS], bottom[TRACKS], top, gap, columns, next;
    unsigned first[TRACKS + 1];
    box_t *fills[TRACKS];
    bool started, table;
    uint8_t vertical[TRACKS];
    item_t items[TRACKS];
    const char *resume;
    unsigned resume_image, count, current;
} row_t;

typedef struct {
    char tag[32], id[64], classes[96];
    css_style_t style;
    const char *link;
    html_span_t href;
    int owner;
    int left, right, pad, margin, number, top, minimum, trailing;
    int float_left, float_bottom, last_margin;
    uint16_t columns[TRACKS];
    unsigned column_count;
    uint32_t backdrop;
    uint8_t cell_pad, spacing;
    unsigned before;
    row_t *row;
    bool block, cell, floating, clipped;
    box_t *fill;
} frame_t;

typedef struct {
    page_t *page;
    frame_t frames[DEPTH];
    css_element_t path[DEPTH];
    int depth, x, y, line_height, align, fraction;
    unsigned first, image;
    int space, ascent, descent;
} layout_t;

static box_t *box(layout_t *l, int x, int y, int w, int h, uint32_t color)
{
    page_t *p = l->page;
    if (y > p->last_y || (h && y + h < p->first_y))
        return NULL;
    if (p->count == sizeof(p->boxes) / sizeof(*p->boxes)) {
        p->limited = true;
        return NULL;
    }
    box_t *b = &p->boxes[p->count++];
    *b = (box_t){.x = x, .y = y, .w = w, .h = h, .color = color};
    return b;
}

static const char *copy_text(page_t *p, const char *s, unsigned n)
{
    if (n >= sizeof(p->text) - p->used) {
        p->limited = true;
        return NULL;
    }
    char *result = p->text + p->used;
    memcpy(result, s, n);
    result[n] = 0;
    p->used += n + 1;
    return result;
}

static const char *link_for(layout_t *l)
{
    frame_t *a = &l->frames[l->frames[l->depth].owner];
    if (a->href.size && !a->link) {
        html_token_t t = {.attributes = a->href};
        char url[URL_SIZE];
        if (html_attribute(&t, "href", url, sizeof(url)) && *url)
            a->link = copy_text(l->page, url, strlen(url));
    }
    return a->link;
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
    if (height || l->line_height)
        l->y += maximum(height, l->line_height);
    l->x = l->y < f->float_bottom ? f->float_left : f->left;
    l->line_height = 0;
    l->fraction = 0;
    l->ascent = l->descent = 0;
    l->space = false;
}

static void word(layout_t *l, const char *s, unsigned bytes)
{
    frame_t *f = &l->frames[l->depth];
    css_style_t style = f->style;
    if (style.offscreen || f->clipped)
        return;
    int size = minimum(64, maximum(10, style.size));
    if (size > 32 && bytes <= 64 && l->x == f->left && !style.nowrap) {
        unsigned fitted;
        int natural = reader_fit(s, bytes, size, style.bold, style.mono, 4096, &fitted) / 64;
        if (natural > f->right - f->left)
            size = maximum(32, size * (f->right - f->left) / natural);
    }
    if (l->space && l->line_height) {
        int dx = l->fraction + l->space;
        l->x += (dx + 32) / 64;
        l->fraction = dx - (dx + 32) / 64 * 64;
    }
    l->space = false;
    while (bytes && !l->page->limited) {
        unsigned skip;
        int limit = style.nowrap ? 4096 : f->right - l->x;
        int advance = reader_fit(s, bytes, size, style.bold, style.pre || style.mono, limit, &skip);
        int width = (advance + l->fraction + 32) / 64;
        if (!strcmp(f->tag, "marquee") && (skip < bytes || l->x + width > f->right)) {
            f->clipped = true;
            return;
        }
        if (!style.nowrap && l->x > f->left && (skip < bytes || l->x + width > f->right)) {
            if (!l->line_height && l->y < f->float_bottom)
                l->y = f->float_bottom;
            newline(l, 0);
            continue;
        }
        if (style.display == CSS_INLINE && style.background != CSS_TRANSPARENT) {
            int pad = style.padding;
            box(l, l->x - pad, l->y, width + pad * 2, size + pad * 2, style.background);
        }
        box_t *b = box(l, l->x, l->y, width, size, style.color);
        if (b) {
            b->fraction = l->fraction;
            b->text = copy_text(l->page, s, skip);
            b->mono = style.pre || style.mono;
            b->size = size;
            b->bold = style.bold;
            b->italic = style.italic;
            b->underline = style.underline;
            b->link = link_for(l);
        }
        l->align = style.align;
        /* The fixed-pitch fallback has a deeper descent on a shared baseline. */
        int height = style.line ? style.line : size + 4;
        int ascent = height * 3 / 4 - ((style.mono || style.pre) && size >= 13);
        l->ascent = maximum(l->ascent, ascent);
        l->descent = maximum(l->descent, height - ascent);
        l->line_height = maximum(l->line_height, l->ascent + l->descent);
        l->x += width;
        if (style.nowrap)
            l->page->extent = maximum(l->page->extent, l->x);
        l->fraction += advance - width * 64;
        bytes -= skip;
        if (bytes) {
            s += skip;
            newline(l, 0);
        }
    }
}

static void text_chunk(layout_t *l, char *s)
{
    page_t *p = l->page;
    frame_t *f = &l->frames[l->depth];
    while (*s && !p->limited) {
        if (isspace(*s)) {
            char c = *s++;
            if (!f->style.pre)
                l->space = (f->style.mono ? 38 : 18) * minimum(36, maximum(10, f->style.size));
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

/* Text tokens can be as long as the document. Decode only a run at a time;
 * only glyphs in the current scroll window survive this pass. */
static void text(layout_t *l, html_span_t span)
{
    if (l->frames[l->depth].style.display == CSS_NONE)
        return;
    while (span.size && !l->page->limited) {
        char buf[4097];
        unsigned n = span.size > 4096 ? 4096 : span.size;
        if (n < span.size) {
            while (n > 4000 && !isspace(span.data[n]))
                n--;
            while (n && (span.data[n] & 0xc0) == 0x80)
                n--;
            if (!n)
                n = 4000;
        }
        if (l->page->source.plain) {
            memcpy(buf, span.data, n);
            buf[n] = 0;
        } else
            html_decode((html_span_t){span.data, n}, buf, sizeof(buf));
        if (l->page->source.latin) {
            char utf8[8193];
            unsigned used = 0, bytes = strlen(buf);
            for (unsigned i = 0; buf[i];) {
                uint32_t ch;
                size_t step = ciel_utf8_decode(buf + i, bytes - i, &ch);
                if (ch == 0xfffd)
                    ch = (unsigned char)buf[i];
                used += ciel_utf8_encode(ch, utf8 + used);
                i += step;
            }
            utf8[used] = 0;
            text_chunk(l, utf8);
        } else
            text_chunk(l, buf);
        span.data += n;
        span.size -= n;
    }
}

static void defaults(css_style_t *s, const char *tag)
{
    static const char *const blocks[] = {"html", "body", "main", "header", "footer", "section", "article",
        "aside", "nav", "div", "address", "ul", "ol", "li", "table", "tr", "figure", "figcaption",
        "dl", "dt", "dd", "details", "summary", "center", "hr", "form", "fieldset", NULL};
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
    else if (!strcmp(tag, "mark"))
        s->background = 0xffed94;
    else if (!strcmp(tag, "code"))
        s->mono = true;
}

static int px(layout_t *l, frame_t *f, css_length_t length)
{
    return minimum(4096, css_pixels(length, f->right - f->left, f->style.size,
                                    l->page->width, l->page->viewport));
}

static int edge(layout_t *l, frame_t *f, bool padding, int side)
{
    const css_style_t *s = &f->style;
    const css_length_t *a = padding ? s->inset : s->outer;
    if ((!padding && s->margin_set) || a[0].value || a[1].value || a[2].value || a[3].value)
        return minimum(240, px(l, f, a[side]));
    return padding ? s->padding : s->margin;
}

static css_length_t dimension(const html_token_t *t, const char *name)
{
    char value[16];
    if (!html_attribute(t, name, value, sizeof(value)))
        return (css_length_t){0};
    unsigned n = 0;
    const char *v = value;
    while (*v >= '0' && *v <= '9') {
        n = n * 10 + *v++ - '0';
        if (n > 4096)
            return (css_length_t){0};
    }
    return (css_length_t){n * 10, *v == '%' ? CSS_PERCENT : CSS_PX};
}

/* Estimate the preferred width of simple text-only columns. The lookahead
 * stops at the next table and never buffers cell contents. */
static void preferred_columns(const char *cursor, int sizes[], int count, int font, bool heading)
{
    html_token_t t;
    int col = -1, line = 0;
    unsigned tokens = 0;
    while (tokens++ < 2048 && html_next(&cursor, &t)) {
        if (t.kind == HTML_START || t.kind == HTML_END) {
            if (!strcmp(t.tag, "table"))
                break;
            if (!strcmp(t.tag, "tr")) col = -1;
            if (!strcmp(t.tag, "td") || !strcmp(t.tag, "th")) {
                if (t.kind == HTML_START)
                    col++;
                line = 0;
            }
            if (!strcmp(t.tag, "br"))
                line = 0;
        } else if (t.kind == HTML_TEXT && col >= 0 && col < count && t.text.size < 1024) {
            unsigned used;
            char decoded[1024];
            html_decode(t.text, decoded, sizeof(decoded));
            line += reader_fit(decoded, strlen(decoded), font, !col && heading, false, 4096, &used) / 64;
            sizes[col] = maximum(sizes[col], line);
        }
    }
}

/* A row needs only the widths of its immediate cells. Skip nested tables,
 * then distribute the unclaimed space across auto/percentage columns. */
static void table_row(layout_t *l, frame_t *parent, const char *cursor)
{
    row_t *r = parent->row;
    int room = parent->right - parent->left, used = 0, n = 0, auto_count = 0, nested = 0;
    frame_t *table = parent;
    while (table > l->frames && strcmp(table->tag, "table"))
        table--;
    const char *start = cursor;
    int padding[TRACKS] = {0}, preferred[TRACKS] = {0}, spans[TRACKS], tracks = 0;
    bool heading = false;
    int font = 0;
    html_token_t t;
    while (n < TRACKS && html_next(&cursor, &t)) {
        if (t.kind != HTML_START && t.kind != HTML_END)
            continue;
        if (!strcmp(t.tag, "table")) {
            if (t.kind == HTML_END && !nested) break;
            nested += t.kind == HTML_START ? 1 : -1;
        }
        if (nested)
            continue;
        if (!strcmp(t.tag, "tr"))
            break;
        if (t.kind != HTML_START || (strcmp(t.tag, "td") && strcmp(t.tag, "th")))
            continue;
        char id[64], classes[96], inline_css[512];
        html_attribute(&t, "id", id, sizeof(id));
        html_attribute(&t, "class", classes, sizeof(classes));
        html_attribute(&t, "style", inline_css, sizeof(inline_css));
        l->path[l->depth] = (css_element_t){t.tag, id, classes};
        int span = maximum(1, minimum(TRACKS, dimension(&t, "colspan").value / 10));
        spans[n] = span;
        tracks += span;
        css_style_t s = {.width = dimension(&t, "width")};
        for (int side = 0; side < 4; side++)
            s.inset[side].value = table->cell_pad * 10;
        css_apply_viewport(&l->page->sheet, l->path, l->depth + 1, inline_css, &s, l->page->width);
        int w = px(l, parent, s.width);
        if (s.width.unit == CSS_PERCENT && s.width.value)
            w = (s.width.value * room + 500) / 1000;
        if (!n && s.nowrap) {
            font = s.size ? s.size : parent->style.size;
            heading = s.bold;
        }
        padding[n] = px(l, parent, s.inset[1]) + px(l, parent, s.inset[3]);
        if (w)
            w += padding[n] + (s.width.unit == CSS_PERCENT && s.border[1] ? 1 : 0);
        else
            auto_count++;
        used += r->width[n++] = w;
    }
    if (!n) {
        r->width[0] = 0;
        spans[0] = tracks = 1;
        n = auto_count = 1;
    }
    int gap = minimum(table->spacing, room / (2 * n));
    room -= gap * (n - 1);
    if (tracks == (int)table->column_count && table != l->frames) {
        for (int i = 0, k = 0; i < n; i++) {
            r->width[i] = gap * (spans[i] - 1);
            for (int j = 0; j < spans[i]; j++)
                r->width[i] += table->columns[k++];
        }
        used = room;
        auto_count = 0;
    } else if (font && auto_count == n && n > 1) {
        preferred_columns(start, preferred, n, font, heading);
        for (int i = 0; i < n; i++)
            used += r->width[i] = preferred[i] + padding[i] + 1;
        if (used > room && r->width[0] < room / 2 && n == 2) {
            r->width[1] = room - r->width[0];
            used = room;
        }
        auto_count = 0;
    }
    int x = 0, sum = 0;
    for (int i = 0; i < n; i++) {
        int w = r->width[i];
        if (!w && room > used)
            w = (room - used) / auto_count;
        sum += w;
        int end = i == n - 1 ? room : used + auto_count * 12 > room ? room * (i + 1) / n :
                  auto_count ? sum : (int)((int64_t)sum * room / used);
        r->x[i] = parent->left + x + gap * i;
        r->width[i] = maximum(1, end - x);
        if (tracks == n && !table->column_count && table != l->frames)
            table->columns[i] = r->width[i];
        x = end;
    }
    if (tracks == n && !table->column_count && table != l->frames)
        table->column_count = n;
    r->columns = n;
    r->top = l->y;
}

/* Keep source slices rather than a DOM. Fall back to source order for
 * mixed content, malformed markup or grids beyond the lookahead budget. */
static void grid_order(layout_t *l, row_t *r, const char *cursor)
{
    unsigned depth = 0, count = 0, image = l->image;
    bool sorted = true;
    for (unsigned tokens = 0; tokens < 4096; tokens++) {
        const char *start = cursor;
        html_token_t t;
        if (!html_next(&cursor, &t)) return;
        if (t.kind == HTML_END && !depth) {
            if (!sorted) {
                r->count = count;
                r->resume = start;
                r->resume_image = image;
            }
            return;
        }
        if (!depth) {
            if (t.kind == HTML_TEXT) {
                for (unsigned i = 0; i < t.text.size; i++)
                    if (!isspace(t.text.data[i])) return;
                continue;
            }
            if (t.kind != HTML_START || count == TRACKS) return;
            char id[64], classes[96], inline_css[512];
            html_attribute(&t, "id", id, sizeof(id));
            html_attribute(&t, "class", classes, sizeof(classes));
            html_attribute(&t, "style", inline_css, sizeof(inline_css));
            l->path[l->depth] = (css_element_t){t.tag, id, classes};
            css_style_t s = {0};
            css_apply_viewport(&l->page->sheet, l->path, l->depth + 1, inline_css, &s, l->page->width);
            r->items[count] = (item_t){start, NULL, image, s.order};
        }
        if (t.kind == HTML_START) {
            if (!strcmp(t.tag, "img")) image++;
            if (!t.empty) depth++;
        } else if (t.kind == HTML_END)
            depth--;
        if (!depth) {
            item_t item = r->items[count];
            item.end = cursor;
            unsigned i = count++;
            while (i && r->items[i-1].order > item.order) {
                r->items[i] = r->items[i-1];
                sorted = false;
                i--;
            }
            r->items[i] = item;
        }
    }
}

static html_span_t trimmed(html_span_t s)
{
    while (s.size && isspace(*s.data)) s.data++, s.size--;
    while (s.size && isspace(s.data[s.size - 1])) s.size--;
    return s;
}

/* Look ahead only through this row. Short flex items use their intrinsic
 * text width; explicit widths, grow factors and grid tracks share the rest. */
static void start_row(layout_t *l, frame_t *f, const char *cursor)
{
    row_t *row = f->row;
    if (row->table) {
        table_row(l, f, cursor);
        return;
    }
    css_style_t *s = &f->style;
    int width = f->right - f->left, gap = minimum(width / 3, px(l, f, s->gap));
    int n = 0, total = 0, grow[TRACKS] = {0}, weights = 0;
    if (s->display == CSS_GRID) {
        int track = px(l, f, s->min_track);
        n = track ? minimum(TRACKS, (width + gap) / (track + gap)) : s->columns;
        n = maximum(1, minimum(n, (width + gap) / (32 + gap)));
        for (int i = 0; i < n; i++) {
            row->width[i] = s->fixed[i];
            /* A leading auto track commonly contains short labels. */
            if (!i && !s->fixed[i] && !s->tracks[i] && n == 2 && s->tracks[1])
                row->width[i] = minimum(width / 3, s->size * 5);
            total += row->width[i];
            weights += grow[i] = row->width[i] ? 0 : maximum(1, s->tracks[i]);
        }
    } else {
        html_token_t t;
        int depth = 0;
        while (n < TRACKS && html_next(&cursor, &t)) {
            if (t.kind == HTML_END) {
                if (!depth) break;
                depth--;
                continue;
            }
            if (!depth && t.kind == HTML_TEXT) {
                html_span_t span = trimmed(t.text);
                if (!span.size) continue;
                unsigned used;
                int w = reader_fit(span.data, span.size, s->size, s->bold, s->mono, width, &used);
                row->width[n] = minimum(width, (w + 63) / 64 + 4);
                total += row->width[n++];
                continue;
            }
            if (t.kind != HTML_START && !(t.kind == HTML_RAW && !strcmp(t.tag, "textarea")))
                continue;
            int prev = depth;
            if (!t.empty && t.kind == HTML_START)
                depth++;
            if (prev || !strcmp(t.tag, "script") || !strcmp(t.tag, "style"))
                continue;
            char id[64], classes[96], inline_css[512], type[32];
            if (html_attribute(&t, "hidden", type, sizeof(type)) ||
                (html_attribute(&t, "type", type, sizeof(type)) && !strcmp(type, "hidden")))
                continue;
            html_attribute(&t, "id", id, sizeof(id));
            html_attribute(&t, "class", classes, sizeof(classes));
            html_attribute(&t, "style", inline_css, sizeof(inline_css));
            l->path[l->depth] = (css_element_t){t.tag, id, classes};
            css_style_t item = {.size = s->size, .mono = s->mono, .bold = s->bold};
            css_apply_viewport(&l->page->sheet, l->path, l->depth + 1, inline_css, &item, l->page->width);
            if (item.display == CSS_NONE || ((item.fixed_position || item.absolute) && item.inert))
                continue;
            int w = px(l, f, item.width);
            if (!w && !item.grow) {
                const char *peek = cursor;
                html_token_t next;
                int h;
                if (form_find(l->page, &t, &w, &h))
                    w += 4;
                else if (!t.empty && html_next(&peek, &next) && next.kind == HTML_TEXT && next.text.size < 80) {
                    unsigned used;
                    int dx = reader_fit(next.text.data, next.text.size, item.size, item.bold,
                                        item.mono, width, &used);
                    w = 4 + px(l, f, item.inset[1]) + px(l, f, item.inset[3]) + (dx + 63) / 64;
                }
            }
            if (s->wrap && n && total + n * gap + maximum(48, w) > width)
                break;
            row->width[n] = minimum(width, w);
            total += row->width[n];
            weights += grow[n++] = item.grow ? item.grow : !w;
        }
        if (!n) {
            n = 1;
            row->width[0] = width;
            total = width;
        }
    }
    gap = minimum(gap, maximum(0, width / n - 24));
    int available = width - (n - 1) * gap;
    if (total > available || (weights && available - total < 24 * n)) {
        for (int i = 0; i < n; i++) {
            grow[i] = 1;
            row->width[i] = 0;
        }
        total = 0;
        weights = n;
    }
    int extra = available - total, x = f->left;
    if (!weights) {
        if (s->justify == CSS_MIDDLE) x += extra / 2;
        if (s->justify == CSS_END) x += extra;
        if (s->justify == CSS_BETWEEN && n > 1) gap += extra / (n - 1);
        if (s->justify == CSS_AROUND) gap += extra / n, x += extra / (2 * n);
    }
    for (int i = 0; i < n; i++) {
        row->x[i] = x;
        if (grow[i]) {
            int add = extra * grow[i] / weights;
            row->width[i] += add;
            weights -= grow[i];
            extra -= add;
        }
        x += row->width[i] + gap;
    }
    row->columns = n;
    row->top = l->y + (row->started ? px(l, f, s->row_gap) : 0);
    row->started = true;
    row->next = 0;
    row->gap = gap;
}

static void end_row(layout_t *l, frame_t *f)
{
    row_t *r = f->row;
    int bottom = r->top;
    for (int i = 0; i < r->next; i++)
        bottom = maximum(bottom, r->bottom[i]);
    for (int i = 0; i < r->next; i++) {
        int diff = bottom - r->bottom[i];
        int align = r->table ? r->vertical[i] : f->style.items;
        if ((r->table || align == CSS_STRETCH) && r->fills[i])
            r->fills[i]->h += diff;
        int dy = align == CSS_MIDDLE ? diff / 2 : align == CSS_END ? diff : 0;
        for (unsigned j = r->first[i]; dy && j < r->first[i + 1]; j++)
            if (!r->table || &l->page->boxes[j] != r->fills[i])
                l->page->boxes[j].y += dy;
    }
    l->y = bottom;
    r->next = 0;
}

static void borders(layout_t *l, frame_t *f, int x, int y, int w, int h)
{
    for (int i = 0; i < 4; i++) {
        int n = f->style.border[i];
        if (!n) continue;
        box_t *b = box(l, x + (i == 1 ? w - n : 0), y + (i == 2 ? h - n : 0),
                       i & 1 ? n : w, i & 1 ? h : n, f->style.border_color[i]);
        if (b) b->dotted = f->style.dotted & (1 << i);
    }
}

static void pop(layout_t *l)
{
    frame_t *f = &l->frames[l->depth];
    if (f->row) {
        if (f->row->next)
            end_row(l, f);
        free(f->row);
    }
    if (f->floating) {
        int spare = maximum(0, f->right - l->x);
        for (unsigned i = f->before; i < l->page->count; i++)
            l->page->boxes[i].x += spare;
        l->x = f[-1].left;
        l->first = l->page->count;
        l->line_height = 0;
        l->ascent = l->descent = l->fraction = 0;
        l->space = false;
    } else if (f->block) {
        newline(l, 0);
        l->y = maximum(maximum(l->y, f->float_bottom) + f->pad, f->top + f->minimum);
        if (f->fill) {
            f->fill->h = l->y - f->fill->y;
            borders(l, f, f->fill->x, f->top, f->fill->w, f->fill->h);
            l->first = l->page->count;
        }
        l->y += f->margin;
        f[-1].last_margin = f->cell ? 0 : f->margin;
        l->x = f[-1].left;
        if (f->cell) {
            row_t *r = f[-1].row;
            r->vertical[r->next] = f->style.vertical;
            r->fills[r->next] = f->fill;
            r->bottom[r->next] = l->y;
            r->first[++r->next] = l->page->count;
            if (r->next == r->columns)
                end_row(l, f - 1);
        }
        if (l->y < l->page->first_y && !f->cell) {
            l->page->count = f->before;
            l->first = f->before;
        }
    }
    if (!f->block && l->line_height)
        l->x += f->trailing;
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

/* Text directly inside a flex or grid container forms an anonymous item. */
static void row_text(layout_t *l, html_span_t span, const char *start)
{
    frame_t *parent = l->frames + l->depth;
    row_t *r = parent->row;
    if (!r || r->table || l->depth + 1 == DEPTH) {
        text(l, span);
        return;
    }
    span = trimmed(span);
    if (!span.size) return;
    if (!r->next) start_row(l, parent, start);
    int i = r->next;
    r->first[i] = l->first = l->page->count;
    l->y = r->top;
    l->x = r->x[i];
    frame_t *f = &l->frames[++l->depth];
    *f = (frame_t){.left = l->x, .right = l->x + r->width[i], .top = l->y, .owner = parent->owner,
                   .style = parent->style, .block = true, .cell = true};
    text(l, span);
    pop(l);
}

static void picture(layout_t *l, const html_token_t *t, unsigned index)
{
    frame_t *f = &l->frames[l->depth];
    unsigned id = index < l->page->inline_count ? l->page->inline_images[index] : 0;
    picture_t *im = id ? &l->page->images[id - 1] : NULL;
    css_style_t *s = &f->style;
    int w = px(l, f, s->width), h = px(l, f, s->height);
    char src[48];
    bool icon = !strncmp(l->page->source.url, "about:", 6) &&
                html_attribute(t, "src", src, sizeof(src)) && !strncmp(src, "icon:", 5);
    if (icon)
        w = h = w == 32 ? 32 : 16;
    if (!im && index < l->page->inline_count && l->page->external[index]) {
        char alt[160];
        if (!html_attribute(t, "alt", alt, sizeof(alt)) || !*alt)
            strcpy(alt, "Image");
        w = minimum(w ? w : 120, maximum(1, f->right - f->left));
        if (l->x + w > f->right) newline(l, 0);
        h = h ? h : 24;
        box_t *b = box(l, l->x, l->y, w, h, 0);
        if (b) {
            b->external = index + 1;
            b->link = link_for(l);
            b->text = copy_text(l->page, alt, strlen(alt));
        }
        l->x += w;
        l->line_height = maximum(l->line_height, h);
        return;
    }
    if (!icon && (!im || !im->pixels)) {
        char alt[160];
        if (!html_attribute(t, "alt", alt, sizeof(alt)))
            strcpy(alt, "[image]");
        word(l, alt, strlen(alt));
        return;
    }
    if (!w) w = minimum(im->width, maximum(1, f->right - f->left));
    if (!h) h = maximum(1, im->height * w / im->width);
    int pl = edge(l, f, true, 3) + s->border[3], pt = edge(l, f, true, 0) + s->border[0];
    int full_w = w + pl + edge(l, f, true, 1) + s->border[1];
    int full_h = h + pt + edge(l, f, true, 2) + s->border[2];
    int ml = edge(l, f, false, 3), mr = edge(l, f, false, 1);
    int mt = edge(l, f, false, 0), mb = edge(l, f, false, 2);
    if (l->space && l->line_height)
        l->x += (l->space + 32) / 64;
    l->space = false;
    if (l->x + full_w + ml + mr > f->right)
        newline(l, 0);
    int x = l->x + ml, y = l->y + mt;
    if (s->align == CSS_CENTER && !l->line_height)
        x += maximum(0, (f->right - x - full_w - mr) / 2);
    box_t *b = box(l, x + pl, y + pt, w, h, 0);
    if (b) {
        if (icon)
            b->icon = copy_text(l->page, src + 5, strlen(src + 5));
        else
            b->image = im;
        b->link = link_for(l);
    }
    borders(l, f, x, y, full_w, full_h);
    l->first = l->page->count;
    l->x = x + full_w + mr;
    if (s->floating) {
        f[-1].float_left = l->x;
        f[-1].float_bottom = y + full_h + mb;
    } else
        l->line_height = maximum(l->line_height, full_h + mt + mb);
}

static void control(layout_t *l, const html_token_t *t)
{
    frame_t *f = &l->frames[l->depth];
    int w, h;
    control_t *field = form_find(l->page, t, &w, &h);
    if (!field)
        return;
    if (l->line_height)
        l->x += 5;
    int preferred = px(l, f, f->style.width);
    if (f->cell && f->style.grow)
        preferred = f->right - f->left;
    w = minimum(preferred ? maximum(24, preferred) : w, f->right - f->left);
    if (l->x + w > f->right)
        newline(l, 0);
    box_t *b = box(l, l->x, l->y, w, h, 0);
    if (b)
        b->control = field;
    l->align = f->style.align;
    l->x += w;
    l->line_height = maximum(l->line_height, h);
}

static void start_tag(layout_t *l, const html_token_t *t, const char *start)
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
    *f = (frame_t){.left = parent->left, .right = parent->right, .owner = parent->owner};
    css_style_t *s = &f->style;
    css_style_t *in = &parent->style;
    *s = (css_style_t){.color = in->color, .align = in->align, .size = in->size, .pre = in->pre,
        .line = in->line, .no_marker = in->no_marker, .mono = in->mono, .nowrap = in->nowrap,
        .bold = in->bold, .italic = in->italic, .underline = in->underline, .items = CSS_STRETCH};
    strcpy(f->tag, tag);
    html_attribute(t, "id", f->id, sizeof(f->id));
    html_attribute(t, "class", f->classes, sizeof(f->classes));
    l->path[l->depth] = (css_element_t){f->tag, f->id, f->classes};
    s->display = CSS_INLINE;
    s->margin = s->padding = 0;
    s->background = CSS_TRANSPARENT;
    defaults(s, tag);
    bool table = !strcmp(tag, "table"), row = !strcmp(tag, "tr");
    bool media = !strcmp(tag, "audio") || !strcmp(tag, "video");
    bool cell = !strcmp(tag, "td") || !strcmp(tag, "th");
    if (table) {
        f->cell_pad = minimum(64, dimension(t, "cellpadding").value / 10);
        f->spacing = minimum(64, dimension(t, "cellspacing").value / 10);
    } else {
        f->cell_pad = parent->cell_pad;
        f->spacing = parent->spacing;
    }
    if (cell)
        for (int side = 0; side < 4; side++)
            s->inset[side].value = f->cell_pad * 10;
    if (table || media || !strcmp(tag, "img")) {
        s->width = dimension(t, "width");
        s->height = dimension(t, "height");
    }
    char attr[URL_SIZE];
    if (cell && html_attribute(t, "valign", attr, sizeof(attr)))
        s->vertical = !strcmp(attr, "middle") ? CSS_MIDDLE : !strcmp(attr, "bottom") ? CSS_END : CSS_START;
    if (html_attribute(t, "align", attr, sizeof(attr))) {
        if (table && !strcmp(attr, "center")) s->auto_margin = true;
        else if (!strcmp(attr, "center")) s->align = CSS_CENTER;
        if (!strcmp(attr, "right")) s->align = CSS_RIGHT;
    }
    if (!strcmp(tag, "a") && html_attribute(t, "href", attr, sizeof(attr)) && *attr) {
        f->owner = l->depth + 1;
        f->href = t->attributes;
        s->color = 0x144ca6;
        s->underline = true;
    }
    html_attribute(t, "style", attr, sizeof(attr));
    css_apply_viewport(&p->sheet, l->path, l->depth + 1, attr, s, p->width);
    if (s->clip_text && s->background != CSS_TRANSPARENT) {
        if (s->color == CSS_TRANSPARENT)
            s->color = s->background;
        s->background = CSS_TRANSPARENT;
        s->gradient = false;
    }
    s->background = over(s->background, parent->backdrop);
    s->gradient_end = over(s->gradient_end, parent->backdrop);
    f->backdrop = s->background == CSS_TRANSPARENT ? parent->backdrop : s->background;
    s->color = over(s->color, f->backdrop);
    for (int i = 0; i < 4; i++)
        s->border_color[i] = over(s->border_color[i], f->backdrop);
    if (table && s->collapse)
        f->spacing = 0;
    if (!strcmp(tag, "body") && s->margin_set) {
        f->left = 0;
        f->right = p->width;
        if (!p->count) l->y = 0;
    }
    if (!strcmp(tag, "marquee") && s->display != CSS_NONE)
        s->display = CSS_BLOCK;
    /* Non-interactive overlays must not displace the document in normal flow. */
    if (parent->style.display == CSS_NONE || ((s->fixed_position || s->absolute) && s->inert) ||
        !strcmp(tag, "head") || !strcmp(tag, "template") ||
        !strcmp(tag, "svg") || !strcmp(tag, "path") ||
        !strcmp(tag, "iframe") || html_attribute(t, "hidden", attr, sizeof(attr)))
        s->display = CSS_NONE;
    if (s->display != CSS_NONE && (!strcmp(tag, "input") || !strcmp(tag, "select") ||
                                  !strcmp(tag, "button") || !strcmp(tag, "textarea"))) {
        if (!form_find(p, t, &(int){0}, &(int){0}))
            s->display = CSS_NONE;
    }
    if (parent->row && s->display != CSS_NONE) {
        row_t *r = parent->row;
        bool span = in->display == CSS_GRID && s->full_row;
        if (span && r->next)
            end_row(l, parent);
        if (!r->next) {
            start_row(l, parent, start);
            l->path[l->depth] = (css_element_t){f->tag, f->id, f->classes};
            if (span) {
                r->columns = 1;
                r->width[0] = parent->right - parent->left;
            }
        }
        r->first[r->next] = p->count;
        f->left = r->x[r->next];
        f->right = f->left + r->width[r->next];
        f->cell = true;
        l->y = r->top;
    }
    f->block = f->cell || s->display == CSS_BLOCK || s->display == CSS_GRID || s->display == CSS_FLEX ||
               (in->display == CSS_FLEX && in->column && s->display != CSS_NONE);
    if (!f->cell && s->floating == CSS_END && s->display == CSS_INLINE && strcmp(tag, "img")) {
        f->floating = true;
        f->before = p->count;
    } else if (f->block) {
        newline(l, 0);
        f->before = p->count;
        int room = maximum(0, (f->right - f->left - 32) / 2);
        int ml = minimum(room, edge(l, f, false, 3)), mr = minimum(room, edge(l, f, false, 1));
        int pl = minimum(room - ml, edge(l, f, true, 3) + s->border[3]);
        int pr = minimum(room - mr, edge(l, f, true, 1) + s->border[1]);
        int pt = edge(l, f, true, 0) + s->border[0];
        f->margin = edge(l, f, false, 2);
        f->pad = edge(l, f, true, 2) + s->border[2];
        if (table) {
            pl += f->spacing;
            pr += f->spacing;
            pt += f->spacing;
        }
        if (row) f->pad += f->spacing;
        if (in->display == CSS_FLEX && in->column && parent->number++)
            l->y += px(l, parent, in->row_gap);
        int top = edge(l, f, false, 0);
        l->y += maximum(0, top - parent->last_margin);
        parent->last_margin = 0;
        f->top = l->y;
        f->minimum = maximum(px(l, f, s->height), px(l, f, s->min_height));
        int w = px(l, f, s->width), max = px(l, f, s->max_width);
        int avail = f->right - f->left - ml - mr;
        if (!w || f->cell) w = avail;
        else if (s->width.unit == CSS_PX && !table) w += pl + pr;
        if (max) w = minimum(w, max + pl + pr);
        w = maximum(w, pl + pr + 1);
        if (s->auto_margin && w < avail)
            ml += (avail - w) / 2;
        f->left += ml;
        f->right = f->left + w;
        p->extent = maximum(p->extent, f->right);
        if (s->background != CSS_TRANSPARENT || s->image || s->border[0] || s->border[1] ||
            s->border[2] || s->border[3] || f->href.size) {
            bool canvas = !strcmp(tag, "body") || !strcmp(tag, "html");
            if (canvas && s->background != CSS_TRANSPARENT) {
                p->background = s->background;
                p->gradient = s->gradient;
                p->gradient_end = s->gradient_end;
            }
            f->fill = box(l, f->left, l->y, w, 0, canvas ? CSS_TRANSPARENT : s->background);
            if (f->fill && !canvas && s->gradient) {
                f->fill->gradient = true;
                f->fill->gradient_end = s->gradient_end;
            }
            if (f->fill && s->image) {
                f->fill->image = &p->images[s->image - 1];
                f->fill->pattern = s->pattern;
                f->fill->tiled = true;
            }
            if (f->fill && f->href.size) {
                l->depth++;
                f->fill->link = link_for(l);
                l->depth--;
            }
            if (f->fill && !strcmp(tag, "header") &&
                (!strcmp(p->source.url, "about:home") || !strcmp(p->source.url, "about:help")))
                f->fill->banner = true;
            l->first = p->count;
        }
        l->y += pt;
        f->left += pl;
        f->right -= pr;
        l->x = f->left;
        if ((row || s->display == CSS_GRID || (s->display == CSS_FLEX && !s->column)) &&
            !t->empty && strcmp(tag, "button") && strcmp(tag, "select")) {
            f->row = calloc(1, sizeof(row_t));
            if (f->row) f->row->table = row;
        }
    } else if (s->display == CSS_INLINE && strcmp(tag, "input") && strcmp(tag, "img")) {
        l->x += edge(l, f, true, 3) + edge(l, f, false, 3);
        f->trailing = edge(l, f, true, 1) + edge(l, f, false, 1);
    }
    l->depth++;
    if (s->display != CSS_NONE) {
        if (*f->id && p->targets < sizeof(p->anchors) / sizeof(*p->anchors)) {
            const char *id = copy_text(p, f->id, strlen(f->id));
            if (id) {
                p->anchors[p->targets].id = id;
                p->anchors[p->targets++].y = f->block ? f->top : l->y;
            }
        }
        if (!strcmp(tag, "br"))
            newline(l, s->line ? s->line : 16);
        else if (!strcmp(tag, "hr")) {
            box(l, f->left, l->y + 6, f->right - f->left, 1, s->color);
            l->first = p->count;
            l->y += 13;
        } else if (!strcmp(tag, "li") && !s->no_marker) {
            char marker[14] = "-";
            if (!strcmp(parent->tag, "ol")) {
                ciel_u32(marker, ++parent->number);
                strcat(marker, ".");
            }
            int x = l->x;
            l->x -= minimum(l->x, (int)strlen(marker) * 8 + 4);
            word(l, marker, strlen(marker));
            l->x = x;
            l->fraction = 0;
        } else if (!strcmp(tag, "img"))
            picture(l, t, index);
        else if (media) {
            for (media_t *m = p->media; m; m = m->next) {
                if (m->tag != t->attributes.data) continue;
                int w = px(l, f, s->width), h = px(l, f, s->height);
                w = minimum(f->right - f->left, w ? w : 300);
                h = (m->video ? (h ? h : 150) : 0) + 32;
                if (l->x + w > f->right)
                    newline(l, 0);
                box_t *b = box(l, l->x, l->y, w, h, 0);
                if (b) {
                    b->media = m;
                    if (m->poster) b->image = &p->images[m->poster - 1];
                }
                l->x += w;
                l->line_height = maximum(l->line_height, h);
                s->display = CSS_NONE;
                break;
            }
        }
        else if (!strcmp(tag, "input") || !strcmp(tag, "button") || !strcmp(tag, "select") ||
                 !strcmp(tag, "textarea")) {
            control(l, t);
            if (!strcmp(tag, "button") || !strcmp(tag, "select"))
                s->display = CSS_NONE;
        }
    }
    if (t->empty)
        pop(l);
}

void page_layout(page_t *p, int width, int scroll, int visible)
{
    if (width == p->width && visible == p->viewport && scroll >= p->first_y && scroll + visible <= p->last_y)
        return;
    p->width = p->extent = width;
    p->viewport = visible;
    p->first_y = maximum(0, scroll - 360);
    p->last_y = scroll + visible + 360;
    p->background = 0xffffff;
    p->gradient = false;
    p->limited = false;
    p->count = p->used = p->targets = 0;
    layout_t l = {.page = p, .x = 10, .y = 10};
    l.frames[0] = (frame_t){.left = 10, .right = maximum(30, width - 10),
        .backdrop = 0xffffff,
        .style = {.color = 0x202831, .background = CSS_TRANSPARENT, .size = 16, .pre = p->source.plain}};
    const char *cursor = p->source.data;
    if (p->source.plain)
        text(&l, (html_span_t){cursor, p->source.size});
    else {
        html_token_t t;
        while (!p->limited) {
            const char *start = cursor;
            if (!html_next(&cursor, &t))
                break;
            if (t.kind == HTML_RAW && !strcmp(t.tag, "textarea")) {
                t.empty = true;
                start_tag(&l, &t, start);
            } else if (t.kind == HTML_START) {
                int depth = l.depth;
                start_tag(&l, &t, start);
                frame_t *f = l.frames + l.depth;
                if (p->ordered && l.depth > depth && f->row && f->style.display == CSS_GRID)
                    grid_order(&l, f->row, cursor);
            } else if (t.kind == HTML_END)
                close_tag(&l, t.tag);
            else if (t.kind == HTML_TEXT)
                row_text(&l, t.text, start);
            row_t *r = l.frames[l.depth].row;
            if (r && r->count && (!r->current || cursor == r->items[r->current-1].end)) {
                if (r->current < r->count) {
                    item_t *item = &r->items[r->current++];
                    cursor = item->begin;
                    l.image = item->image;
                } else {
                    cursor = r->resume;
                    l.image = r->resume_image;
                    r->count = 0;
                }
            }
        }
    }
    while (l.depth)
        pop(&l);
    newline(&l, 0);
    p->height = l.y;
    p->pan = minimum(p->pan, p->extent - p->width);
    if (!p->first_y) {
        p->content = false;
        for (unsigned i = 0; i < p->count; i++)
            if (p->boxes[i].text || p->boxes[i].image || p->boxes[i].control || p->boxes[i].media) {
                p->content = true;
                break;
            }
    }
}

/* Parabolic half-waves, with subpixel heights for the thin bright edges. */
static int wave(int phase)
{
    int x = phase & 255;
    int value = x * (256 - x) / 16;
    return phase & 256 ? -value : value;
}

static int ribbon(int distance)
{
    int d = distance < 0 ? -distance : distance;
    int fade = maximum(0, 256 - d);
    return (fade * fade >> 10) + maximum(0, 120 - d * 7);
}

/* Paint only the current tile. Both internal pages share the same masthead. */
static void masthead(ciel_canvas_t *c, const box_t *b, int y)
{
    int x0 = maximum(0, c->tx - b->x), x1 = minimum(b->w, c->tx + c->width - b->x);
    int y0 = maximum(0, c->ty - y), y1 = minimum(b->h, c->ty + c->height - y);
    if (y0 >= y1 || x0 >= x1) return;
    for (int x = x0; x < x1; x++) {
        int t = x * 256 / b->w;
        int a = b->h * 12 + wave(t * 2 - 12) * b->h / 256;
        int z = b->h * 14 + wave(t + 60) * b->h / 400;
        int clear = minimum(256, maximum(48, (x - 220) * 3));
        uint32_t sky = mix(0x031349, 0x064498, t);
        uint32_t light = mix(0x074399, 0x60adff, t);
        for (int dy = y0; dy < y1; dy++) {
            int v = dy * 256 / b->h;
            uint32_t color = mix(sky, light, v * (v + 256) / 512);
            int shine = ribbon(dy * 16 - a) + ribbon(dy * 16 - z) * 3 / 4;
            if (!(x % 3) && !(dy % 3))
                shine += (38 - v / 10) * minimum(64, maximum(8, b->w - x - 88)) / 64;
            if (!(x % 24) || !(dy % 22)) shine += 11;
            c->tile[(y + dy - c->ty) * c->width + b->x + x - c->tx] =
                mix(color, 0xf4fbff, minimum(240, shine * clear / 256));
        }
    }
    if (b->w >= 318)
        ciel_canvas_icon(c, "ciel_white", b->x + b->w - (b->w >= 416 ? 98 : 88), y + 15, 32);
}

static void draw_image(ciel_canvas_t *c, const box_t *b, int y)
{
    const picture_t *im = b->image;
    if (b->tiled && b->color != CSS_TRANSPARENT)
        ciel_canvas_fill(c, b->x, y, b->w, b->h, b->color);
    if (!im->pixels || !im->width || !im->height)
        return;
    int w = im->width, h = im->height;
    int ox = b->pattern & CSS_CENTER_X ? (b->w - w) / 2 : 0;
    int oy = b->pattern & CSS_CENTER_Y ? (b->h - h) / 2 : 0;
    int start = maximum(0, c->tx - b->x), end = minimum(b->w, c->tx + c->width - b->x);
    for (int j = maximum(0, c->ty - y); j < minimum(b->h, c->ty + c->height - y); j++) {
        int sy = b->tiled ? j - oy : j * h / b->h;
        if (b->pattern & CSS_REPEAT_Y)
            sy = (sy % h + h) % h;
        if (sy < 0 || sy >= h) continue;
        for (int i = start; i < end; i++) {
            int sx = b->tiled ? i - ox : i * w / b->w;
            if (b->pattern & CSS_REPEAT_X)
                sx = (sx % w + w) % w;
            if (sx < 0 || sx >= w) continue;
            int k = sy * w + sx;
            uint32_t src = im->pixels[im->indices ? im->indices[k] : k];
            unsigned alpha = src >> 24;
            uint32_t *dst = c->tile + (y + j - c->ty) * c->width + (b->x + i - c->tx);
            if (alpha == 255)
                *dst = src & 0xffffff;
            else if (alpha) {
                uint32_t blend = 0;
                for (unsigned shift = 0; shift < 24; shift += 8) {
                    unsigned a = (src >> shift) & 255, d = (*dst >> shift) & 255;
                    blend |= ((a * alpha + d * (255 - alpha)) / 255) << shift;
                }
                *dst = blend;
            }
        }
    }
}

static void gradient_fill(ciel_canvas_t *c, int x, int y, int w, int h, uint32_t from, uint32_t to)
{
    int end = minimum(c->ty + c->height, y + h);
    for (int row = maximum(y, c->ty); row < end; row++)
        ciel_canvas_fill(c, x, row, w, 1, mix(from, to, (unsigned)(row - y) * 256 / h));
}

void page_draw(const page_t *p, ciel_canvas_t *c, int scroll, const char *focus)
{
    if (p->gradient)
        gradient_fill(c, 0, BAR, p->width, p->viewport, p->background, p->gradient_end);
    else
        ciel_canvas_fill(c, 0, 0, p->width, c->surface_height, p->background);
    c->tx += p->pan;
    c->surface_width += p->pan;
    for (unsigned i = 0; i < p->count; i++) {
        const box_t *b = &p->boxes[i];
        int y = BAR + b->y - scroll;
        if (y + b->h <= c->ty || y >= c->ty + c->height ||
            b->x + b->w + 6 <= c->tx || b->x >= c->tx + c->width)
            continue;
        bool selected = focus && b->link == focus;
        if (b->banner)
            masthead(c, b, y);
        else if (b->icon)
            ciel_canvas_icon(c, b->icon, b->x, y, b->w);
        else if (b->external) {
            ciel_canvas_fill(c, b->x, y, b->w, b->h, 0xdfeaf5);
            ciel_canvas_frame(c, b->x, y, b->w, b->h, selected ? c->theme->accent : 0x93aaca);
            if (b->text && b->w > 10 && b->h >= 16)
                ciel_canvas_text(c, b->x + 5, y + (b->h - 16) / 2, b->w - 10, b->text, 0x294870);
        } else if (b->media) {
            if (b->image && b->image->pixels) {
                box_t poster = *b;
                poster.h -= 32;
                draw_image(c, &poster, y);
            }
            player_draw(c, b, y, p->focused_media == b->media);
        } else if (b->control)
            form_draw(c, b->control, (ciel_box_t){b->x, y, b->w, b->h}, p->active == b->control);
        else if (b->image) {
            draw_image(c, b, y);
            if (selected)
                ciel_canvas_frame(c, b->x, y, b->w, b->h, c->theme->accent);
        } else if (!b->text) {
            if (b->dotted) {
                bool horizontal = b->w > b->h;
                for (int k = 0; k < (horizontal ? b->w : b->h); k += 2)
                    ciel_canvas_fill(c, b->x + (horizontal ? k : 0), y + (horizontal ? 0 : k), 1, 1, b->color);
            } else if (b->gradient)
                gradient_fill(c, b->x, y, b->w, b->h, b->color, b->gradient_end);
            else if (b->color != CSS_TRANSPARENT)
                ciel_canvas_fill(c, b->x, y, b->w, b->h, b->color);
            if (selected)
                ciel_canvas_frame(c, b->x, y, b->w, b->h, c->theme->accent);
        }
        else if (b->color != CSS_TRANSPARENT) {
            if (selected)
                ciel_canvas_fill(c, b->x, y, b->w, b->h, c->theme->selection);
            uint32_t color = selected ? c->theme->accent_text : b->color;
            reader_draw(c, b, y, color);
            if (b->underline)
                ciel_canvas_fill(c, b->x, y + b->h - 1, b->w, 1, color);
        }
    }
    c->tx -= p->pan;
    c->surface_width -= p->pan;
    if (!p->content && p->height < p->viewport) {
        ciel_canvas_fill(c, 0, BAR, p->width, p->viewport, c->theme->surface);
        ciel_canvas_text(c, 18, BAR + 22, p->width - 36,
                         *p->title ? p->title : "No visible content", c->theme->foreground);
        ciel_canvas_text(c, 18, BAR + 54, p->width - 36,
                         p->scripts ? "This page may require JavaScript." : "This document is empty.",
                         c->theme->muted);
    }
}
