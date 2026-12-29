#include "internal.h"
#include <ciel/text.h>
#include <ctype.h>

typedef struct {
    uint16_t code, unicode;
} mapping_t;
typedef struct {
    span_t name;
    unsigned char key[128];
    unsigned flags, count, wide, first;
    mapping_t *map;
    uint16_t widths[256];
} face_t;
typedef struct {
    float sx, sy, tx, ty, size, ax, ay, x, y, line, leading;
    uint32_t color, stroke;
    float thickness;
    face_t *font;
} state_t;
typedef struct {
    const pdf_t *pdf;
    pdf_emit_fn emit;
    void *ctx;
    unsigned height, depth, fonts, partial, budget;
    face_t faces[24];
    state_t state, stack[24];
    span_t resources;
    pdf_item_t rect;
    float start_x, start_y;
    int path;
} page_t;

static float number(span_t v)
{
    int negative = starts(v, '-');
    if (negative || starts(v, '+')) skip(&v, 1);
    float n = 0, fraction = 0;
    for (unsigned i = 0; i < v.n; i++) {
        int c = v.p[i];
        if (c == '.') fraction = 0.1f;
        else if (!isdigit(c)) break;
        else if (fraction) {
            n += (c - '0') * fraction;
            fraction *= .1f;
        } else if (n < 1000000)
            n = n * 10 + c - '0';
    }
    return negative ? -n : n;
}

static int coord(float x)
{
    return x >= -32767 && x <= 32767 ? (int)(x + (x < 0 ? -.5f : .5f)) : 0;
}

static int contains(span_t s, const char *word)
{
    unsigned n = strlen(word);
    for (unsigned i = 0; i + n <= s.n; i++)
        if (!memcmp(s.p + i, word, n)) return 1;
    return 0;
}

static unsigned hex(int c)
{
    if (isdigit(c)) return c - '0';
    if (isxdigit(c)) return tolower(c) - 'a' + 10;
    return 0;
}

static unsigned code(span_t s)
{
    unsigned v = 0;
    for (unsigned i = 1; i + 1 < s.n && i <= 4; i++)
        v = v * 16 + hex(s.p[i]);
    return v;
}

static int cmap(face_t *f, span_t s)
{
    int mode = 0;
    while (s.n) {
        span_t t = pdf_token(&s);
        if (IS(t, "beginbfchar")) mode = 1;
        else if (IS(t, "beginbfrange")) mode = 2;
        else if (IS(t, "endbfchar") || IS(t, "endbfrange")) mode = 0;
        else if (mode && starts(t, '<')) {
            unsigned lo = code(t), hi = mode == 2 ? code(pdf_token(&s)) : lo;
            if (t.n == 6) f->wide = 1;
            span_t v = pdf_token(&s);
            int array = starts(v, '[');
            if (array) skip(&v, 1);
            unsigned base = code(v);
            for (unsigned i = lo; i <= hi; i++) {
                if (f->count == 4096) return -1;
                if (!(f->count % 128)) {
                    void *next = realloc(f->map, (f->count + 128) * sizeof(mapping_t));
                    if (!next) return -1;
                    f->map = next;
                }
                unsigned u = array ? code(pdf_token(&v)) : base + i - lo;
                f->map[f->count++] = (mapping_t){i, u};
            }
        }
    }
    return 0;
}

static face_t *font(page_t *p, span_t name)
{
    for (unsigned i = 0; i < p->fonts; i++)
        if (same(name, p->faces[i].name)) return p->faces + i;
    if (p->fonts == 24 || name.n > sizeof(p->faces[0].key)) {
        p->partial = 1;
        return NULL;
    }
    face_t *f = &p->faces[p->fonts++];
    /* A font can survive the inflated content stream that selected it. */
    memcpy(f->key, name.p, name.n);
    f->name = (span_t){f->key, name.n};
    span_t fonts = pdf_resolve(p->pdf, GET(p->resources, "Font"));
    span_t dict = pdf_resolve(p->pdf, pdf_field(fonts, name));
    span_t base = GET(dict, "BaseFont");
    if (contains(base, "Bold")) f->flags |= PDF_BOLD;
    if (contains(base, "Italic") || contains(base, "Oblique")) f->flags |= PDF_ITALIC;
    f->wide = IS(GET(dict, "Subtype"), "/Type0");
    f->first = pdf_uint(GET(dict, "FirstChar"));
    span_t widths = pdf_resolve(p->pdf, GET(dict, "Widths"));
    if (starts(widths, '[')) {
        skip(&widths, 1);
        for (unsigned i = 0; i < 256 && widths.n; i++)
            f->widths[i] = pdf_uint(pdf_token(&widths));
    }
    const object_t *map = pdf_ref(p->pdf, GET(dict, "ToUnicode"));
    if (map) {
        span_t s;
        void *buf;
        if (pdf_stream(map, &s, &buf, 128 * 1024) || cmap(f, s)) p->partial = 1;
        free(buf);
    } else if (f->wide)
        p->partial = 1;
    return f;
}

static unsigned unicode(const face_t *f, unsigned c)
{
    static const uint16_t win[] = {
        0x20ac, '?', 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021,
        0x2c6, 0x2030, 0x160, 0x2039, 0x152, '?', 0x17d, '?',
        '?', 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
        0x2dc, 0x2122, 0x161, 0x203a, 0x153, '?', 0x17e, 0x178
    };
    if (f)
        for (unsigned i = 0; i < f->count; i++)
            if (f->map[i].code == c)
                return f->map[i].unicode == 0xf0b7 ? 0x2022 : f->map[i].unicode;
    return c >= 128 && c < 160 ? win[c - 128] : c;
}

static int byte(span_t *s, int literal)
{
    while (s->n) {
        int c = *s->p;
        skip(s, 1);
        if (!literal) {
            if (isspace(c)) continue;
            int n = hex(c) * 16;
            while (s->n && isspace(*s->p)) skip(s, 1);
            if (s->n) {
                n += hex(*s->p);
                skip(s, 1);
            }
            return n;
        }
        if (c != '\\' || !s->n) return c;
        c = *s->p;
        skip(s, 1);
        if (c == '\r' && starts(*s, '\n')) skip(s, 1);
        if (c == '\n' || c == '\r') continue;
        if (c >= '0' && c <= '7') {
            c -= '0';
            for (int i = 0; i < 2 && s->n && *s->p >= '0' && *s->p <= '7'; i++) {
                c = c * 8 + *s->p - '0';
                skip(s, 1);
            }
            return c & 255;
        }
        return c == 'n' || c == 't' || c == 'r' ? ' ' : c;
    }
    return -1;
}

static int send(page_t *p, pdf_item_t *item)
{
    if (item->width <= 0 || item->height <= 0) return 0;
    return p->emit(p->ctx, item) ? PDF_ABORT : 0;
}

static int show(page_t *p, span_t text)
{
    state_t *g = &p->state;
    face_t *f = g->font;
    int array = starts(text, '[');
    if (array) skip(&text, 1);
    float start = g->x;
    char line[2048];
    unsigned used = 0;
    int size = abs(coord(g->size * g->ay * g->sy));
    while (text.n) {
        span_t t = array ? pdf_token(&text) : text;
        if (!array) text.n = 0;
        if (!t.n || starts(t, ']')) break;
        int literal = starts(t, '(');
        if (!literal && !starts(t, '<')) {
            float offset = number(t);
            g->x -= offset * g->size * g->ax / 1000;
            if (offset < -180 && used && line[used - 1] != ' ' && used < sizeof(line))
                line[used++] = ' ';
            continue;
        }
        if (t.n < 2) return PDF_INVALID;
        skip(&t, 1);
        t.n--;
        while (t.n) {
            int c = byte(&t, literal);
            if (c < 0) break;
            if (f && f->wide) {
                int low = byte(&t, literal);
                if (low < 0) return PDF_INVALID;
                c = c * 256 + low;
            }
            unsigned u = unicode(f, c);
            if (used > sizeof(line) - 4) {
                p->partial = 1;
                break;
            }
            used += ciel_utf8_encode(u < 32 ? ' ' : u, line + used);
            unsigned advance = f && c - f->first < 256 ? f->widths[c - f->first] : 0;
            if (!advance) advance = u == ' ' ? 278 : 520;
            g->x += advance * g->size * g->ax / 1000;
        }
    }
    if (!used || !size) return 0;
    int x = coord(g->sx * start + g->tx);
    int y = coord(p->height - (g->sy * g->y + g->ty)) - size * 4 / 5;
    pdf_item_t item = {.type = PDF_TEXT, .x = x, .y = y,
        .width = abs(coord((g->x - start) * g->sx)), .height = size,
        .data = line, .bytes = used, .color = g->color, .flags = f ? f->flags : 0};
    return send(p, &item);
}

static pdf_item_t box(page_t *p, float x, float y, float w, float h)
{
    state_t *g = &p->state;
    int left = coord(g->tx + x * g->sx), bottom = coord(p->height - (g->ty + y * g->sy));
    int dx = coord(w * g->sx), dy = coord(h * g->sy);
    return (pdf_item_t){.type = PDF_RECT, .x = dx < 0 ? left + dx : left,
        .y = dy > 0 ? bottom - dy : bottom, .width = abs(dx), .height = abs(dy), .color = g->color};
}

static int image(page_t *p, span_t name)
{
    span_t images = pdf_resolve(p->pdf, GET(p->resources, "XObject"));
    const object_t *obj = pdf_ref(p->pdf, pdf_field(images, name));
    if (!obj || !IS(GET(obj->value, "Subtype"), "/Image")) return PDF_PARTIAL;
    pdf_item_t item = box(p, 0, 0, 1, 1);
    item.image_width = pdf_uint(GET(obj->value, "Width"));
    item.image_height = pdf_uint(GET(obj->value, "Height"));
    if (IS(GET(obj->value, "Filter"), "/DCTDecode")) {
        item.type = PDF_JPEG;
        item.data = obj->stream.p;
        item.bytes = obj->stream.n;
        return send(p, &item);
    }
    span_t cs = GET(obj->value, "ColorSpace");
    if ((!IS(cs, "/DeviceRGB") && !IS(cs, "/DeviceGray")) ||
        pdf_uint(GET(obj->value, "BitsPerComponent")) != 8 ||
        GET(obj->value, "DecodeParms").n || !item.image_width || !item.image_height ||
        item.image_width > 4096 || item.image_height > 4096)
        return PDF_PARTIAL;
    item.type = IS(cs, "/DeviceRGB") ? PDF_RGB : PDF_GRAY;
    item.bytes = item.image_width * item.image_height * (item.type == PDF_RGB ? 3 : 1);
    span_t decoded;
    void *buf;
    int rc = PDF_PARTIAL;
    if (!pdf_stream(obj, &decoded, &buf, 768 * 1024) && decoded.n == item.bytes) {
        item.data = decoded.p;
        rc = send(p, &item);
    }
    free(buf);
    return rc;
}

static unsigned component(span_t s)
{
    float f = number(s);
    return f < 0 ? 0 : f > 1 ? 255 : (unsigned)(255 * f + .5f);
}

static int commands(page_t *p, span_t s)
{
    state_t *g = &p->state;
    span_t args[8];
    int n = 0;
    while (s.n) {
        span_t op = pdf_token(&s);
        if (!op.n) break;
        if (!isalpha(*op.p) && *op.p != '\'' && *op.p != '"') {
            if (n < 8) args[n++] = op;
            continue;
        }
        int rc = 0;
        if (IS(op, "q")) {
            if (p->depth == 24) return PDF_LIMIT;
            p->stack[p->depth++] = *g;
        } else if (IS(op, "Q") && p->depth)
            *g = p->stack[--p->depth];
        else if (IS(op, "cm") && n == 6) {
            g->tx += g->sx * number(args[4]);
            g->ty += g->sy * number(args[5]);
            g->sx *= number(args[0]);
            g->sy *= number(args[3]);
            if (number(args[1]) || number(args[2])) p->partial = 1;
        } else if (IS(op, "RG") && n == 3)
            g->stroke = component(args[0]) << 16 | component(args[1]) << 8 | component(args[2]);
        else if (IS(op, "G") && n)
            g->stroke = component(args[0]) * 0x010101;
        else if (IS(op, "rg") && n == 3)
            g->color = component(args[0]) << 16 | component(args[1]) << 8 | component(args[2]);
        else if (IS(op, "g") && n)
            g->color = component(args[0]) * 0x010101;
        else if (IS(op, "w") && n)
            g->thickness = number(args[0]);
        else if (IS(op, "m") && n == 2) {
            if (p->path) p->partial = 1;
            p->path = 1;
            p->start_x = number(args[0]);
            p->start_y = number(args[1]);
        } else if (IS(op, "l") && n == 2 && p->path) {
            float w = number(args[0]) - p->start_x, h = number(args[1]) - p->start_y;
            if ((w && h) || p->path != 1) {
                p->partial = 1;
                p->path = 0;
            } else {
                p->rect = box(p, p->start_x, p->start_y, w ? w : g->thickness, h ? h : g->thickness);
                if (!p->rect.width) p->rect.width = 1;
                if (!p->rect.height) p->rect.height = 1;
                p->path = 2;
            }
        } else if (IS(op, "re") && n == 4)
            p->rect = box(p, number(args[0]), number(args[1]), number(args[2]), number(args[3]));
        else if (IS(op, "f") || IS(op, "f*") || IS(op, "B") || IS(op, "n") || IS(op, "S")) {
            if (p->path == 2 && IS(op, "S")) {
                p->rect.color = g->stroke;
                rc = send(p, &p->rect);
            } else if (p->rect.width && !IS(op, "n") && !IS(op, "S") && !p->path) {
                p->rect.color = g->color;
                rc = send(p, &p->rect);
            } else if (!IS(op, "n"))
                p->partial = 1;
            p->path = 0;
            p->rect.width = 0;
        } else if (IS(op, "Do") && n)
            rc = image(p, args[0]);
        else if (IS(op, "BT")) {
            g->ax = g->ay = 1;
            g->line = g->x = g->y = 0;
        } else if (IS(op, "Tf") && n == 2) {
            g->font = font(p, args[0]);
            g->size = number(args[1]);
        } else if (IS(op, "Tm") && n == 6) {
            g->ax = number(args[0]);
            g->ay = number(args[3]);
            g->line = g->x = number(args[4]);
            g->y = number(args[5]);
        } else if ((IS(op, "Td") || IS(op, "TD")) && n == 2) {
            g->line += number(args[0]) * g->ax;
            g->x = g->line;
            g->y += number(args[1]) * g->ay;
            if (IS(op, "TD")) g->leading = -number(args[1]);
        } else if (IS(op, "TL") && n)
            g->leading = number(args[0]);
        else if (IS(op, "T*") || IS(op, "'") || IS(op, "\"")) {
            g->x = g->line;
            g->y -= g->leading * g->ay;
            if (n) rc = show(p, args[n - 1]);
        } else if ((IS(op, "Tj") || IS(op, "TJ")) && n)
            rc = show(p, args[0]);
        else if (IS(op, "BI") || IS(op, "sh") || IS(op, "c")) {
            p->partial = 1;
            if (IS(op, "BI")) break;
        }
        if (rc < 0) return rc;
        if (rc == PDF_PARTIAL) p->partial = 1;
        n = 0;
    }
    return PDF_OK;
}

static int content(page_t *p, const object_t *obj)
{
    if (!obj) return PDF_INVALID;
    span_t data;
    void *buf;
    if (!p->budget) return PDF_LIMIT;
    int rc = pdf_stream(obj, &data, &buf, p->budget);
    if (!rc) {
        p->budget -= data.n;
        rc = commands(p, data);
    }
    free(buf);
    return rc;
}

int pdf_render(const pdf_t *pdf, unsigned page, unsigned *width, unsigned *height,
               pdf_emit_fn emit, void *ctx)
{
    if (!pdf || page >= pdf->pages || !width || !height || !emit) return PDF_INVALID;
    span_t dict = pdf->page[page]->value, resources = {0}, media = {0};
    span_t refs = GET(dict, "Contents");
    for (int i = 0; i < 32 && dict.n; i++) {
        if (!resources.n) resources = pdf_resolve(pdf, GET(dict, "Resources"));
        if (!media.n) media = pdf_resolve(pdf, GET(dict, "MediaBox"));
        dict = pdf_resolve(pdf, GET(dict, "Parent"));
    }
    if (!starts(media, '[')) return PDF_INVALID;
    skip(&media, 1);
    float x = number(pdf_token(&media)), y = number(pdf_token(&media));
    *width = coord(number(pdf_token(&media)) - x);
    *height = coord(number(pdf_token(&media)) - y);
    if (!*width || !*height || *width > 8192 || *height > 8192) return PDF_LIMIT;
    page_t *p = calloc(1, sizeof(*p));
    if (!p) return PDF_LIMIT;
    p->pdf = pdf;
    p->ctx = ctx;
    p->emit = emit;
    p->height = *height;
    p->resources = resources;
    p->budget = 512 * 1024;
    p->state = (state_t){.tx = -x, .ty = -y, .sx = 1, .sy = 1, .ax = 1, .ay = 1, .size = 12};
    int rc = 0;
    const object_t *obj = pdf_ref(pdf, refs);
    if (obj && starts(obj->value, '[')) refs = obj->value;
    if (starts(refs, '[')) {
        skip(&refs, 1);
        refs.n--;
        while (refs.n && !rc) {
            span_t ref = pdf_value(&refs);
            if (ref.n) rc = content(p, pdf_ref(pdf, ref));
        }
    } else if (refs.n)
        rc = content(p, obj);
    if (!rc && p->partial) rc = PDF_PARTIAL;
    for (unsigned i = 0; i < p->fonts; i++) free(p->faces[i].map);
    free(p);
    return rc;
}
