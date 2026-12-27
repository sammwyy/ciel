#include "internal.h"
#include <ciel/mm/heap.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/mm/memory.h>
#include <ciel/lib/string.h>

void wm_drop_cache(window_t *win)
{
    kfree(win->surface);
    win->surface = NULL;
    win->surface_words = 0;
    win->surface_valid = false;
}

bool wm_surface_resize(window_t *win)
{
    if (win->retained || !memory_policy()->cache_windows)
        return false;
    size_t words = (size_t)MAX(0, win->frame.w) *
                   (size_t)MAX(0, win->frame.h);
    if (win->surface && win->surface_words == words)
        return true;
    wm_drop_cache(win);
    if (!words || pmm_free_bytes() < words * sizeof(uint32_t) + 1024 * 1024)
        return false;
    win->surface = (uint32_t *)kmalloc(words * sizeof(uint32_t));
    if (!win->surface)
        return false;
    win->surface_words = words;
    return true;
}

bool wm_window_cached(const window_t *win)
{
    return win && win->surface_valid && win->surface &&
           win->surface_words ==
               (size_t)MAX(0, win->frame.w) * (size_t)MAX(0, win->frame.h);
}

void wm_blit_window(window_t *win)
{
    if (!wm_window_cached(win))
        return;
    const fb_info_t *fb = gfx_info();
    rect_t visible = rect_intersect(win->frame,
                                    rect_make(0, 0, fb->width, fb->height));
    visible = rect_intersect(visible, gfx_clip_current());
    if (rect_empty(visible))
        return;
    for (int y = visible.y; y < visible.y + visible.h; y++) {
        int sy = y - win->frame.y;
        int sx = visible.x - win->frame.x;
        if (sy < 2) {
            uint32_t *dst = fb->back + (size_t)y * fb->width + visible.x;
            const uint32_t *src =
                win->surface + (size_t)sy * win->frame.w + sx;
            for (int i = 0; i < visible.w; i++)
                if (!wm_is_top_corner_cut(sx + i, sy, win->frame.w))
                    dst[i] = src[i];
        } else {
            memcpy(fb->back + (size_t)y * fb->width + visible.x,
                   win->surface + (size_t)sy * win->frame.w + sx,
                   (size_t)visible.w * sizeof(uint32_t));
        }
    }
    gfx_mark_dirty(visible.x, visible.y, visible.w, visible.h);
}
