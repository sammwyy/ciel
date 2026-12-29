#pragma once
#include <pdf.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const unsigned char *p;
    unsigned n;
} span_t;
typedef struct {
    unsigned id;
    span_t value, stream;
} object_t;
typedef struct block {
    struct block *next;
    void *data;
} block_t;
struct pdf {
    object_t *objects;
    unsigned count, pages, expanded;
    const object_t **page;
    block_t *storage;
};
static inline int same(span_t a, span_t b)
{
    return a.n && a.n == b.n && !memcmp(a.p, b.p, a.n);
}
#define IS(a, s) same(a, (span_t){(const unsigned char *)(s), sizeof(s) - 1})
static inline int starts(span_t a, int c) { return a.n && a.p[0] == c; }
static inline void skip(span_t *s, unsigned n) { s->p += n; s->n -= n; }
span_t pdf_token(span_t *s);
span_t pdf_value(span_t *s);
span_t pdf_field(span_t dict, span_t key);
#define GET(a, key) pdf_field(a, (span_t){(const unsigned char *)"/" key, sizeof(key)})
unsigned pdf_uint(span_t s);
const object_t *pdf_ref(const pdf_t *pdf, span_t s);
span_t pdf_resolve(const pdf_t *pdf, span_t s);
int pdf_stream(const object_t *obj, span_t *out, void **owned, unsigned limit);
