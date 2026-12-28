#pragma once
#include <ciel/widgets.h>
#include <css.h>

enum { URL_SIZE = 512, PAGE_BYTES = 128 * 1024, MAX_IMAGES = 3, TRACK = 16, BAR = 38, STATUS = 24 };

typedef struct {
    char *data;
    unsigned size, capacity, limit;
    char url[URL_SIZE];
    const char *error;
    bool plain;
} resource_t;

bool resolve(const char *base, const char *ref, char out[URL_SIZE]);
bool resource_load(resource_t *r, const char *url, unsigned limit, bool document);
bool subresource(resource_t *r, const char *base, const char *ref, unsigned limit);

typedef struct {
    uint32_t *pixels;
    unsigned width, height;
} picture_t;

typedef struct {
    int x, y, w, h;
    uint32_t color;
    const char *text, *link;
    const picture_t *image;
    uint8_t size;
    bool bold, italic, underline;
} box_t;

typedef struct {
    resource_t source;
    char title[96];
    css_rule_t rules[96];
    css_sheet_t sheet;
    picture_t images[MAX_IMAGES];
    unsigned image_count;
    uint32_t background;
    int width, height;
    bool limited, partial;
    unsigned count, used, targets;
    struct { const char *id; int y; } anchors[96];
    box_t boxes[2048];
    char text[PAGE_BYTES + 1];
} page_t;

page_t *page_open(const char *url, const char **error);
void page_close(page_t *p);
void page_layout(page_t *p, int width);
void page_draw(const page_t *p, ciel_canvas_t *c, int scroll, const char *focus);
