#pragma once
#include <ciel/reader.h>
#include <office.h>
#include <pdf.h>

enum { PAPER_W = 520, PAPER_H = 688 };
typedef struct {
    int x, y, w, h;
    unsigned page, offset, size, color, flags;
    uint32_t *pixels;
    unsigned iw, ih;
} run_t;
typedef struct {
    run_t *runs;
    char *text;
    unsigned count, used, pixels, width, height, page;
    bool partial;
} layout_t;
typedef struct {
    pdf_t *pdf;
    void *mapping;
    unsigned length, pages;
    int format;
    layout_t layout;
} document_t;

const char *document_open(document_t *doc, const char *path);
const char *document_page(document_t *doc, unsigned index);
void document_close(document_t *doc);
