#include <ciel/api.h>
#include <stdlib.h>
#include "bridge.h"
#include "raster.h"

/* IDirectDraw v1, windowed XRGB8888 surfaces. All vtable entries use
 * stdcall, including unsupported operations (callee pops arguments). */
enum { INVALID = 0x80070057, UNSUPPORTED = 0x80004001, FAILED = 0x80004005,
       PRIMARY = 0x200, OFFSCREEN = 0x40, COLOR_FILL = 0x400 };
typedef struct {
    unsigned size, flags, height, width, pitch, buffers, reserved[3];
    void *pixels;
    unsigned keys[8], format[8], caps;
} desc_t;
_Static_assert(sizeof(desc_t) == 108, "DDSURFACEDESC");
typedef struct {
    void *const *methods;
    unsigned refs, width, height;
    int window;
} draw_t;
typedef struct {
    void *const *methods;
    unsigned refs;
    object_t *image;
    int locked, window;
} surface_t;

static int WINAPI no1(void *p) { (void)p; return UNSUPPORTED; }
static int WINAPI no2(void *p, unsigned a) { (void)a; return no1(p); }
static int WINAPI no3(void *p, unsigned a, unsigned b) { (void)b; return no2(p,a); }
static int WINAPI no4(void *p, unsigned a, unsigned b, unsigned c) { (void)c; return no3(p,a,b); }
static int WINAPI no5(void *p, unsigned a, unsigned b, unsigned c, unsigned d)
{
    (void)d; return no4(p,a,b,c);
}
static int WINAPI no6(void *p, unsigned a, unsigned b, unsigned c, unsigned d, unsigned e)
{
    (void)e; return no5(p,a,b,c,d);
}

static unsigned WINAPI surface_ref(surface_t *s) { return ++s->refs; }
static unsigned WINAPI surface_release(surface_t *s)
{
    if (--s->refs) return s->refs;
    free(s->image);
    free(s);
    return 0;
}
static unsigned WINAPI draw_ref(draw_t *d) { return ++d->refs; }
static unsigned WINAPI draw_release(draw_t *d)
{
    if (--d->refs) return d->refs;
    free(d);
    return 0;
}

static int WINAPI describe(surface_t *s, desc_t *out)
{
    if (!out || out->size != sizeof(*out)) return INVALID;
    *out = (desc_t){.size = sizeof(*out), .flags = 0x100f, .width = s->image->width,
        .height = s->image->height, .pitch = s->image->width*4,
        .format = {32, 64, 0, 32, 0xff0000, 0xff00, 255, 0},
        .caps = s->window < 0 ? OFFSCREEN : PRIMARY};
    return 0;
}
static int rect(const object_t *image, rect_t *area)
{
    return area->x >= 0 && area->y >= 0 && area->right > area->x && area->bottom > area->y &&
           area->right <= image->width && area->bottom <= image->height;
}
static int publish(surface_t *s)
{
    return s->window < 0 || present(s->window, s->image) ? 0 : FAILED;
}
static int WINAPI lock(surface_t *s, rect_t *area, desc_t *out, unsigned flags, void *event)
{
    (void)flags;
    if (s->locked || event || (area && !rect(s->image, area)) || describe(s, out))
        return INVALID;
    out->pixels = s->image->pixels + (area ? area->y*s->image->width + area->x : 0);
    out->flags |= 0x800;
    s->locked = 1;
    return 0;
}
static int WINAPI unlock(surface_t *s, void *pixels)
{
    (void)pixels;
    if (!s->locked) return INVALID;
    s->locked = 0;
    return publish(s);
}
static int WINAPI blt(surface_t *dst, rect_t *to, surface_t *src, rect_t *from,
                       unsigned flags, const unsigned *fx)
{
    if (dst->locked || (flags & ~(COLOR_FILL | 0x1000000u))) return UNSUPPORTED;
    object_t *b = dst->image;
    rect_t target = to ? *to : (rect_t){0, 0, b->width, b->height};
    if (!rect(b, &target)) return INVALID;
    int w = target.right-target.x, h = target.bottom-target.y;
    if (flags & COLOR_FILL) {
        if (!fx || fx[0] < 84) return INVALID;
        dc_t dc = {.items = {[BITMAP] = b}};
        fill(&dc, target.x, target.y, w, h, fx[20]);
    } else {
        if (!src || src->locked) return INVALID;
        object_t *a = src->image;
        rect_t source = from ? *from : (rect_t){0, 0, a->width, a->height};
        if (!rect(a, &source) || source.right-source.x != w || source.bottom-source.y != h)
            return INVALID;
        for (int i = 0; i < h; i++) {
            int y = a == b && target.y > source.y ? h-i-1 : i;
            memmove(b->pixels+(target.y+y)*b->width+target.x,
                    a->pixels+(source.y+y)*a->width+source.x, w*4);
        }
    }
    return publish(dst);
}
static int WINAPI fast(surface_t *dst, unsigned x, unsigned y, surface_t *src, rect_t *from, unsigned flags)
{
    if (!src || x > 4096 || y > 4096 || (flags & ~16u) || (from && !rect(src->image, from)))
        return INVALID;
    rect_t to = {x, y, x+(from ? from->right-from->x : src->image->width),
                       y+(from ? from->bottom-from->y : src->image->height)};
    return blt(dst, &to, src, from, 0, NULL);
}
static int WINAPI available(surface_t *s) { (void)s; return 0; }
static void *const surface_methods[] = {
    no3, surface_ref, surface_release, no2, no2, blt, no4, fast,
    no3, no3, no4, no3, no3, no2, no2, no2,
    no3, no2, no2, no3, no2, no2, describe, no3,
    available, lock, no2, available, no2, no3, no3, no2,
    unlock, no6, no2, no3
};

static int WINAPI create_surface(draw_t *d, const desc_t *desc, surface_t **out, void *outer)
{
    if (!desc || desc->size != sizeof(*desc) || !out || outer) return INVALID;
    *out = NULL;
    int primary = !!(desc->caps & PRIMARY);
    if ((!primary && !(desc->caps & OFFSCREEN)) || (desc->caps & (0x10 | 8)) ||
        (desc->flags & 0x800) || ((desc->flags & 0x1000) && desc->format[3] != 32))
        return UNSUPPORTED;
    unsigned w = desc->width, h = desc->height;
    if (primary) {
        ciel_gui_size_t size;
        if (d->window < 0 || ciel_gui_surface_size(d->window, &size)) return FAILED;
        w = d->width ? d->width : size.width;
        h = d->height ? d->height : size.height;
        if (ciel_gui_surface_config(d->window, w, h)) return FAILED;
    }
    surface_t *s = calloc(1, sizeof(*s));
    if (!s) return FAILED;
    *s = (surface_t){surface_methods, 1, bitmap(w, h), 0, primary ? d->window : -1};
    if (!s->image) { free(s); return FAILED; }
    *out = s;
    return 0;
}

static int WINAPI cooperative(draw_t *d, unsigned hwnd, unsigned flags)
{
    if (flags != 8 || hwnd > INT32_MAX) return UNSUPPORTED;
    d->window = (int)hwnd-1;
    return 0;
}
static int WINAPI mode(draw_t *d, unsigned width, unsigned height, unsigned bpp)
{
    if (bpp != 32 || !width || !height || width > 4096 || height > 4096)
        return UNSUPPORTED;
    d->width = width;
    d->height = height;
    return 0;
}
static int WINAPI restore(draw_t *d) { d->width = d->height = 0; return 0; }
static void *const methods[] = {
    no3, draw_ref, draw_release, no1, no4, no5, create_surface, no3,
    no5, no5, no1, no3, no2, no3, no2, no2, no2, no2, no2,
    restore, cooperative, mode, no3
};

static int WINAPI DirectDrawCreate(void *guid, draw_t **out, void *outer)
{
    if (!out || guid || outer) return INVALID;
    *out = calloc(1, sizeof(draw_t));
    if (!*out) return FAILED;
    **out = (draw_t){methods, 1, 0, 0, -1};
    return 0;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (symbol) { EXPORT(DirectDrawCreate); }
    return NULL;
}
