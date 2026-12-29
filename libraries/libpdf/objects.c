#include "internal.h"
#include <ctype.h>
#include <deflate.h>

static void spaces(span_t *s)
{
    while (s->n) {
        if (starts(*s, '%')) {
            while (s->n && !starts(*s, '\r') && !starts(*s, '\n'))
                skip(s, 1);
        } else if (isspace(*s->p) || !*s->p)
            skip(s, 1);
        else
            break;
    }
}

/* Return composite tokens whole, so field lookups never see keys inside
 * nested resources, literal strings or marked-content metadata. */
static span_t token(span_t *s, unsigned depth)
{
    spaces(s);
    if (!s->n)
        return (span_t){0};
    const unsigned char *p = s->p;
    int c = *p;
    skip(s, 1);
    if (c == '(') {
        int level = 1;
        while (s->n && level) {
            int ch = *s->p;
            skip(s, 1);
            if (ch == '\\' && s->n) skip(s, 1);
            if (ch == '(') level++;
            if (ch == ')') level--;
        }
        if (level) goto bad;
    } else if (c == '[' || (c == '<' && starts(*s, '<'))) {
        if (depth >= 32) goto bad;
        if (c == '<') skip(s, 1);
        for (;;) {
            spaces(s);
            if (c == '[' && starts(*s, ']')) {
                skip(s, 1);
                break;
            }
            if (c == '<' && s->n >= 2 && !memcmp(s->p, ">>", 2)) {
                skip(s, 2);
                break;
            }
            if (!token(s, depth + 1).n) goto bad;
        }
    } else if (c == '<') {
        while (s->n && !starts(*s, '>')) skip(s, 1);
        if (!s->n) goto bad;
        skip(s, 1);
    } else if (!strchr(")]>", c)) {
        while (s->n && !isspace(*s->p) && !strchr("()<>[]/%", *s->p))
            skip(s, 1);
    }
    return (span_t){p, s->p - p};
bad:
    s->n = 0;
    return (span_t){0};
}

span_t pdf_token(span_t *s) { return token(s, 0); }

unsigned pdf_uint(span_t s)
{
    unsigned v = 0;
    for (unsigned i = 0; i < s.n && isdigit(s.p[i]); i++) {
        if (v > 100000000)
            return 0;
        v = v * 10 + s.p[i] - '0';
    }
    return v;
}

span_t pdf_value(span_t *s)
{
    span_t v = pdf_token(s);
    if (v.n && isdigit(*v.p)) {
        span_t rest = *s;
        spaces(&rest);
        if (rest.n && isdigit(*rest.p)) {
            pdf_token(&rest);
            spaces(&rest);
            if (starts(rest, 'R') && IS(pdf_token(&rest), "R")) {
                v.n = rest.p - v.p;
                *s = rest;
            }
        }
    }
    return v;
}

span_t pdf_field(span_t dict, span_t key)
{
    if (dict.n >= 4 && !memcmp(dict.p, "<<", 2)) {
        skip(&dict, 2);
        dict.n -= 2;
        while (dict.n) {
            span_t name = pdf_token(&dict);
            span_t value = pdf_value(&dict);
            if (same(name, key))
                return value;
        }
    }
    return (span_t){0};
}

const object_t *pdf_ref(const pdf_t *pdf, span_t s)
{
    if (!s.n || s.p[s.n - 1] != 'R')
        return NULL;
    unsigned id = pdf_uint(s);
    for (unsigned i = pdf->count; i; i--)
        if (pdf->objects[i - 1].id == id)
            return pdf->objects + i - 1;
    return NULL;
}

span_t pdf_resolve(const pdf_t *pdf, span_t s)
{
    const object_t *obj = pdf_ref(pdf, s);
    return obj ? obj->value : s;
}

typedef struct {
    span_t src;
    unsigned char *data;
    unsigned used, capacity;
} inflater_t;

static int pull(void *ctx, void *dst, unsigned count)
{
    inflater_t *f = ctx;
    if (count > f->src.n) count = f->src.n;
    memcpy(dst, f->src.p, count);
    skip(&f->src, count);
    return count;
}

static int push(void *ctx, const void *src, unsigned n)
{
    inflater_t *f = ctx;
    if (f->used + n > f->capacity) {
        unsigned cap = (f->used + n + 4095) & ~4095u;
        void *p = realloc(f->data, cap);
        if (!p) return -1;
        f->data = p;
        f->capacity = cap;
    }
    memcpy(f->data + f->used, src, n);
    f->used += n;
    return 0;
}

static int ascii85(span_t s, span_t *out, void **owned, unsigned limit)
{
    if (!s.n || s.n > limit)
        return PDF_LIMIT;
    unsigned cap = s.n > limit / 4 ? limit : s.n * 4;
    unsigned char *buf = malloc(cap);
    if (!buf) return PDF_LIMIT;
    unsigned n = 0, digits = 0;
    uint64_t v = 0;
    for (unsigned i = 0; i < s.n; i++) {
        int ch = s.p[i];
        if (isspace(ch)) continue;
        if (ch == '~' && i + 1 < s.n && s.p[i + 1] == '>') {
            if (digits == 1) break;
            unsigned left = digits ? digits - 1 : 0;
            while (digits++ < 5) v = v * 85 + 84;
            if (left > cap - n) break;
            for (unsigned j = 0; j < left; j++)
                buf[n++] = v >> (24 - j * 8);
            *owned = buf;
            *out = (span_t){buf, n};
            return 0;
        }
        if (ch == 'z' && !digits)
            digits = 5;
        else if (ch >= '!' && ch <= 'u') {
            v = v * 85 + ch - '!';
            digits++;
        } else break;
        if (digits == 5) {
            if (cap - n < 4 || v > UINT32_MAX) break;
            for (int j = 24; j >= 0; j -= 8)
                buf[n++] = v >> j;
            digits = v = 0;
        }
    }
    free(buf);
    return PDF_INVALID;
}

int pdf_stream(const object_t *obj, span_t *out, void **owned, unsigned limit)
{
    *owned = NULL;
    *out = obj->stream;
    span_t filters = GET(obj->value, "Filter");
    if (starts(filters, '[')) {
        skip(&filters, 1);
        filters.n--;
    }
    while (filters.n) {
        span_t name = pdf_token(&filters);
        if (!name.n) break;
        void *prev = *owned;
        *owned = NULL;
        int rc = 0;
        if (IS(name, "/ASCII85Decode"))
            rc = ascii85(*out, out, owned, limit);
        else if (IS(name, "/FlateDecode")) {
            inflater_t f = {.src = *out};
            if (deflate_decode((codec_stream_t){&f, pull, push}, DEFLATE_ZLIB, limit)) {
                free(f.data);
                rc = PDF_INVALID;
            } else {
                *owned = f.data;
                *out = (span_t){f.data, f.used};
            }
        } else
            rc = PDF_PARTIAL;
        free(prev);
        if (rc) return rc;
    }
    return out->n > limit ? PDF_LIMIT : PDF_OK;
}

static int append(pdf_t *pdf, object_t obj)
{
    if (!obj.id || !obj.value.n) return PDF_INVALID;
    if (pdf->count >= 8192) return PDF_LIMIT;
    if (!(pdf->count % 128)) {
        void *p = realloc(pdf->objects, (pdf->count + 128) * sizeof(obj));
        if (!p) return PDF_LIMIT;
        pdf->objects = p;
    }
    pdf->objects[pdf->count++] = obj;
    return 0;
}

static int unpack(pdf_t *pdf, const object_t *obj)
{
    unsigned count = pdf_uint(GET(obj->value, "N")), first = pdf_uint(GET(obj->value, "First"));
    span_t data;
    void *buf;
    if (!count || count > 8192 || pdf->expanded >= 512 * 1024)
        return PDF_LIMIT;
    int rc = pdf_stream(obj, &data, &buf, 512 * 1024 - pdf->expanded);
    if (rc || first >= data.n) {
        free(buf);
        return PDF_INVALID;
    }
    if (buf) {
        block_t *b = malloc(sizeof(*b));
        if (!b) { free(buf); return PDF_LIMIT; }
        *b = (block_t){pdf->storage, buf};
        pdf->storage = b;
    }
    pdf->expanded += data.n;
    span_t index = {data.p, first};
    for (unsigned i = 0; i < count; i++) {
        unsigned id = pdf_uint(pdf_token(&index)), at = pdf_uint(pdf_token(&index));
        if (at >= data.n - first) return PDF_INVALID;
        span_t body = data;
        skip(&body, first + at);
        rc = append(pdf, (object_t){.id = id, .value = pdf_value(&body)});
        if (rc) return rc;
    }
    return 0;
}

/* Index indirect objects without reading binary payloads as PDF syntax.
 * Indirect lengths are common in Writer exports, before the length object. */
static int scan(pdf_t *pdf, span_t s)
{
    unsigned a = 0, b = 0;
    while (s.n) {
        span_t v = pdf_token(&s);
        if (GET(v, "Encrypt").n) return PDF_ENCRYPTED;
        if (IS(v, "obj") && a) {
            object_t obj = {.id = a, .value = pdf_value(&s)};
            span_t end = pdf_token(&s);
            if (IS(end, "stream")) {
                if (starts(s, '\r')) skip(&s, 1);
                if (starts(s, '\n')) skip(&s, 1);
                span_t len = GET(obj.value, "Length");
                unsigned n = pdf_uint(len);
                if (len.n && len.p[len.n - 1] != 'R') {
                    if (n > s.n) return PDF_INVALID;
                    obj.stream = (span_t){s.p, n};
                    skip(&s, n);
                } else {
                    for (n = 0; n + 9 <= s.n; n++)
                        if (s.p[n] == 'e' && !memcmp(s.p + n, "endstream", 9)) break;
                    if (n + 9 > s.n) return PDF_INVALID;
                    obj.stream = (span_t){s.p, n};
                    skip(&s, n);
                    if (n && obj.stream.p[n - 1] == '\n') obj.stream.n--;
                    if (obj.stream.n && obj.stream.p[obj.stream.n - 1] == '\r') obj.stream.n--;
                }
                if (!IS(pdf_token(&s), "endstream")) return PDF_INVALID;
                end = pdf_token(&s);
            }
            if (!IS(end, "endobj")) return PDF_INVALID;
            if (GET(obj.value, "Encrypt").n) return PDF_ENCRYPTED;
            int rc = append(pdf, obj);
            if (rc) return rc;
        }
        a = b;
        b = pdf_uint(v);
    }
    unsigned count = pdf->count;
    for (unsigned i = 0; i < count; i++)
        if (IS(GET(pdf->objects[i].value, "Type"), "/ObjStm")) {
            int rc = unpack(pdf, &pdf->objects[i]);
            if (rc) return rc;
        }
    return 0;
}

static int pages(pdf_t *pdf, const object_t *node, unsigned depth, unsigned *left)
{
    if (!node || !*left || depth > 32) return PDF_INVALID;
    (*left)--;
    if (IS(GET(node->value, "Type"), "/Page")) {
        pdf->page[pdf->pages++] = node;
        return 0;
    }
    span_t kids = pdf_resolve(pdf, GET(node->value, "Kids"));
    if (!starts(kids, '[')) return PDF_INVALID;
    skip(&kids, 1);
    kids.n--;
    while (kids.n) {
        span_t child = pdf_value(&kids);
        if (!child.n) break;
        if (pages(pdf, pdf_ref(pdf, child), depth + 1, left)) return PDF_INVALID;
    }
    return 0;
}

int pdf_open(pdf_t **out, const void *data, unsigned bytes)
{
    if (!out || !data || bytes < 8 || memcmp(data, "%PDF-", 5)) return PDF_INVALID;
    if (bytes > 32 * 1024 * 1024) return PDF_LIMIT;
    pdf_t *pdf = calloc(1, sizeof(*pdf));
    if (!pdf) return PDF_LIMIT;
    int rc = scan(pdf, (span_t){data, bytes});
    if (!rc) {
        pdf->page = calloc(pdf->count, sizeof(*pdf->page));
        if (!pdf->page) rc = PDF_LIMIT;
    }
    if (!rc) {
        unsigned left = pdf->count;
        for (unsigned i = pdf->count; i; i--) {
            span_t dict = pdf->objects[i - 1].value;
            if (IS(GET(dict, "Type"), "/Catalog")) {
                rc = pages(pdf, pdf_ref(pdf, GET(dict, "Pages")), 0, &left);
                break;
            }
        }
        if (!pdf->pages) rc = PDF_INVALID;
    }
    if (rc) pdf_close(pdf);
    else *out = pdf;
    return rc;
}

unsigned pdf_pages(const pdf_t *pdf) { return pdf ? pdf->pages : 0; }

void pdf_close(pdf_t *pdf)
{
    if (!pdf) return;
    while (pdf->storage) {
        block_t *b = pdf->storage;
        pdf->storage = b->next;
        free(b->data);
        free(b);
    }
    free(pdf->objects);
    free(pdf->page);
    free(pdf);
}
