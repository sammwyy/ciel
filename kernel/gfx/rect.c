#include <ciel/gfx/graphics.h>

bool rect_empty(rect_t r)
{
    return r.w <= 0 || r.h <= 0;
}

unsigned rect_subtract(rect_t a, rect_t cut, rect_t out[4])
{
    rect_t r = rect_intersect(a, cut);
    if (rect_empty(a))
        return 0;
    if (rect_empty(r)) {
        out[0] = a;
        return 1;
    }
    unsigned n = 0;
    if (r.y > a.y)
        out[n++] = rect_make(a.x, a.y, a.w, r.y - a.y);
    if (r.y + r.h < a.y + a.h)
        out[n++] = rect_make(a.x, r.y + r.h, a.w, a.y + a.h - r.y - r.h);
    if (r.x > a.x)
        out[n++] = rect_make(a.x, r.y, r.x - a.x, r.h);
    if (r.x + r.w < a.x + a.w)
        out[n++] = rect_make(r.x + r.w, r.y, a.x + a.w - r.x - r.w, r.h);
    return n;
}

rect_t rect_intersect(rect_t a, rect_t b)
{
    int x0 = MAX(a.x, b.x);
    int y0 = MAX(a.y, b.y);
    int x1 = MIN(a.x + a.w, b.x + b.w);
    int y1 = MIN(a.y + a.h, b.y + b.h);
    return rect_make(x0, y0, MAX(0, x1 - x0), MAX(0, y1 - y0));
}
