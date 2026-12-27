#include <ciel/gfx/graphics.h>

bool rect_empty(rect_t r)
{
    return r.w <= 0 || r.h <= 0;
}

rect_t rect_intersect(rect_t a, rect_t b)
{
    int x0 = MAX(a.x, b.x);
    int y0 = MAX(a.y, b.y);
    int x1 = MIN(a.x + a.w, b.x + b.w);
    int y1 = MIN(a.y + a.h, b.y + b.h);
    return rect_make(x0, y0, MAX(0, x1 - x0), MAX(0, y1 - y0));
}
