#pragma once
#include <stdbool.h>
#include <stdint.h>

enum tool {
    SELECT,
    PICK,
    PENCIL,
    BRUSH,
    SPRAY,
    BUCKET,
    ERASER,
    TEXT,
    LINE,
    RECTANGLE,
    ELLIPSE,
    TRIANGLE,
    ZOOM,
    HAND,
    TOOLS
};
enum tip { ROUND, SQUARE, NIB };
typedef struct {
    int x, y, w, h;
} rect_t;
typedef struct {
    int w, h;
    uint32_t *pixels;
} image_t;
typedef struct {
    enum tool tool;
    enum tip tip;
    int size;
    uint32_t color;
    bool filled;
} pen_t;

typedef struct edit edit_t;
typedef struct tile tile_t;
typedef struct {
    image_t image;
    tile_t **tiles;
    edit_t *undo, *redo, *active;
    unsigned revision, saved, sequence, bytes;
    bool failed;
} document_t;

static inline int min(int a, int b)
{
    return a < b ? a : b;
}
static inline int max(int a, int b)
{
    return a > b ? a : b;
}
static inline int clamp(int x, int a, int b)
{
    return min(max(x, a), b);
}
static inline bool inside(rect_t r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}

uint32_t over(uint32_t dst, uint32_t src);
image_t image_create(int w, int h);
image_t extract(image_t src, rect_t r);
void replace_image(document_t *d, image_t image);
bool resize_image(document_t *d, rect_t area);
bool begin_edit(document_t *d);
void cancel_edit(document_t *d);
bool commit_edit(document_t *d);
void history(document_t *d, bool redo);
void pixel(document_t *d, int x, int y, uint32_t color);
void stroke(document_t *d, pen_t pen, int x, int y, int end_x, int end_y);
void shape(document_t *d, pen_t pen, int x, int y, int end_x, int end_y);
void flood(document_t *d, int x, int y, uint32_t color);
void paste(document_t *d, image_t src, int x, int y);
void clear_area(document_t *d, rect_t r);
