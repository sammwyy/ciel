#include <stdlib.h>
#include "bridge.h"
#include "raster.h"
#include "wide.h"

static object_t stock[20] = {
    [0] = {.kind = BRUSH, .color = 0xffffff}, [4] = {.kind = BRUSH},
    [5] = {.kind = BRUSH, .color = ~0u}, [6] = {.kind = PEN, .width = 1, .color = 0xffffff},
    [7] = {.kind = PEN, .width = 1}, [8] = {.kind = PEN},
    [13] = {.kind = FONT, .width = 8, .height = 16},
};

static object_t *WINAPI GetStockObject(unsigned id)
{
    if (id == 11 || id == 12 || id == 14 || id == 16 || id == 17)
        id = 13;
    return id < 20 && stock[id].kind ? stock + id : NULL;
}

static object_t *object(int kind, int width, int height, unsigned color)
{
    object_t *o = calloc(1, sizeof(*o));
    if (o)
        *o = (object_t){kind, width, height, rgb(color), NULL, 0};
    return o;
}

static object_t *WINAPI CreatePen(int style, unsigned width, unsigned color)
{
    return width > 128 ? NULL : object(PEN, style == 5 ? 0 : width ? width : 1, 0, color);
}
static object_t *WINAPI CreateSolidBrush(unsigned color) { return object(BRUSH, 0, 0, color); }
static object_t *WINAPI CreateFontA(int h, int w, int angle, int orient, int weight, int italic,
    int underline, int strike, int charset, int precision, int clip, int quality, int family, const char *face)
{
    (void)angle; (void)orient; (void)weight; (void)italic; (void)underline; (void)strike;
    (void)charset; (void)precision; (void)clip; (void)quality; (void)family; (void)face;
    if (h < -128 || h > 128 || w < 0 || w > 128)
        return NULL;
    h = h ? abs(h) : 16;
    return object(FONT, w ? w : (h + 1)/2, h, 0);
}

static dc_t *WINAPI CreateCompatibleDC(dc_t *source)
{
    (void)source;
    dc_t *dc = calloc(1, sizeof(*dc));
    if (dc) {
        dc->background = 0xffffff;
        dc->items[PEN] = stock + 7;
        dc->items[BRUSH] = stock;
        dc->items[FONT] = stock + 13;
        dc->items[BITMAP] = dc->owned = bitmap(1, 1);
        if (!dc->items[BITMAP]) { free(dc); return NULL; }
        dc->owned->selected = 2; /* ownership plus the initial selection */
    }
    return dc;
}

static int is_stock(object_t *item)
{
    return (uintptr_t)item - (uintptr_t)stock < sizeof(stock);
}

static object_t *WINAPI SelectObject(dc_t *dc, object_t *item)
{
    if (!dc || !item || item->kind < PEN || item->kind > BITMAP)
        return NULL;
    object_t *old = dc->items[item->kind];
    if (old && !is_stock(old) && old->selected)
        old->selected--;
    if (!is_stock(item))
        item->selected++;
    dc->items[item->kind] = item;
    return old;
}

static int WINAPI DeleteObject(object_t *obj)
{
    if (!obj || is_stock(obj) || obj->selected)
        return 0;
    free(obj);
    return 1;
}

static int WINAPI DeleteDC(dc_t *dc)
{
    if (!dc || !dc->owned)
        return 0;
    for (int i = PEN; i <= BITMAP; i++) {
        object_t *o = dc->items[i];
        if (o && !is_stock(o) && o->selected)
            o->selected--;
    }
    dc->owned->selected--;
    DeleteObject(dc->owned);
    free(dc);
    return 1;
}
static object_t *WINAPI CreateCompatibleBitmap(dc_t *dc, int w, int h)
{
    (void)dc;
    return bitmap(w, h);
}

static unsigned WINAPI SetTextColor(dc_t *dc, unsigned color)
{
    unsigned old = dc->text;
    dc->text = rgb(color);
    return rgb(old);
}
static unsigned WINAPI SetBkColor(dc_t *dc, unsigned color)
{
    unsigned old = dc->background;
    dc->background = rgb(color);
    return rgb(old);
}
static int WINAPI SetBkMode(dc_t *dc, int mode)
{
    int old = dc->transparent ? 1 : 2;
    dc->transparent = mode == 1;
    return old;
}
static int WINAPI TextOutA(dc_t *dc, int x, int y, const char *s, int n)
{
    if (!dc || !s || n < 0) return 0;
    label(dc, x, y, s, n);
    return 1;
}
static int WINAPI TextOutW(dc_t *dc, int x, int y, const wide_t *s, int n)
{
    if (!dc || !s || n < 0 || n > 4096) return 0;
    char *text = malloc(n + 1);
    if (!text) return 0;
    for (int i = 0; i < n; i++)
        text[i] = s[i] < 256 ? s[i] : '?';
    label(dc, x, y, text, n);
    free(text);
    return 1;
}

static unsigned WINAPI GetPixel(dc_t *dc, unsigned x, unsigned y)
{
    object_t *b = dc->items[BITMAP];
    return b && x < (unsigned)b->width && y < (unsigned)b->height ?
        rgb(b->pixels[y*b->width+x]) : ~0u;
}
static unsigned WINAPI SetPixel(dc_t *dc, unsigned x, unsigned y, unsigned color)
{
    if (GetPixel(dc, x, y) == ~0u)
        return ~0u;
    fill(dc, x, y, 1, 1, rgb(color));
    return color;
}
static int WINAPI MoveToEx(dc_t *dc, int x, int y, int *previous)
{
    if (previous) { previous[0] = dc->x; previous[1] = dc->y; }
    dc->x = x; dc->y = y;
    return 1;
}
static int WINAPI LineTo(dc_t *dc, int endx, int endy)
{
    int x = dc->x, y = dc->y;
    if (x < -65536 || x > 65536 || y < -65536 || y > 65536 ||
        endx < -65536 || endx > 65536 || endy < -65536 || endy > 65536)
        return 0;
    object_t *p = dc->items[PEN];
    int dx = abs(endx - x), dy = -abs(endy - y), error = dx + dy;
    while (x != endx || y != endy) {
        fill(dc, x, y, p ? p->width : 1, p ? p->width : 1, p ? p->color : 0);
        int e = error * 2;
        if (e >= dy) { error += dy; x += x < endx ? 1 : -1; }
        if (e <= dx) { error += dx; y += y < endy ? 1 : -1; }
    }
    return MoveToEx(dc, x, y, NULL);
}
static int WINAPI Rectangle(dc_t *dc, int x, int y, int r, int b)
{
    object_t *brush = dc->items[BRUSH], *pen = dc->items[PEN];
    int w, h;
    if (__builtin_sub_overflow(r, x, &w) || __builtin_sub_overflow(b, y, &h) || w <= 0 || h <= 0)
        return 0;
    if (!brush || brush->color != ~0u)
        fill(dc, x, y, w, h, brush ? brush->color : 0xffffff);
    unsigned color = pen ? pen->color : 0;
    int n = pen ? pen->width : 1;
    if (n > w) n = w;
    if (n > h) n = h;
    fill(dc, x, y, w, n, color);
    fill(dc, x, b-n, w, n, color);
    fill(dc, x, y, n, h, color);
    fill(dc, r-n, y, n, h, color);
    return 1;
}

static int WINAPI BitBlt(dc_t *dest, int x, int y, int w, int h, dc_t *src, int sx, int sy, unsigned op)
{
    if (!src || !dest || op != 0xcc0020 || x < 0 || y < 0 || sx < 0 || sy < 0 || w < 0 || h < 0)
        return 0;
    object_t *a = src->items[BITMAP], *b = dest->items[BITMAP];
    if (!a || !b || w > a->width - sx || w > b->width - x || h > a->height - sy || h > b->height - y)
        return 0;
    for (int i = 0; i < h; i++) {
        int j = a == b && y > sy ? h - i - 1 : i;
        memmove(b->pixels + (y+j)*b->width + x, a->pixels + (sy+j)*a->width + sx, w*4);
    }
    return 1;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol) return NULL;
    EXPORT(CreateCompatibleDC); EXPORT(DeleteDC); EXPORT(CreateCompatibleBitmap);
    EXPORT(SelectObject); EXPORT(DeleteObject); EXPORT(GetStockObject);
    EXPORT(CreateSolidBrush); EXPORT(CreatePen); EXPORT(CreateFontA); EXPORT_AS("CreateFontW", CreateFontA);
    EXPORT(SetTextColor); EXPORT(SetBkColor); EXPORT(SetBkMode); EXPORT(TextOutA); EXPORT(TextOutW);
    EXPORT(GetPixel); EXPORT(SetPixel); EXPORT(MoveToEx); EXPORT(LineTo); EXPORT(Rectangle); EXPORT(BitBlt);
    return NULL;
}
