#include "internal.h"
#include <ciel/mm/heap.h>
#include <ciel/mm/memory_policy.h>
#include <ciel/mm/memory.h>
#include <ciel/lib/string.h>
#include <ciel/proc/process.h>
#include <ciel/user_window.h>

void wm_drop_cache(window_t *win)
{
    unsigned pid = win->surface ? desktop_user_window_pid(win) : 0;
    kfree(win->surface);
    win->surface = NULL;
    win->surface_words = 0;
    win->surface_valid = false;
    if (pid)
        wm_account_graphics(pid);
}

void wm_reclaim_cache(size_t target_bytes)
{
    for (window_t *w = wm_bottom(); w && pmm_free_bytes() < target_bytes; w = w->above)
        if (w->surface)
            wm_drop_cache(w);
}

bool wm_surface_resize(window_t *win)
{
    if (win->retained || !memory_policy()->cache_windows || gfx_info()->band_h > 0)
        return false;
    size_t words = (size_t)MAX(0, win->frame.w) *
                   (size_t)MAX(0, win->frame.h);
    if (win->surface && win->surface_words == words)
        return true;
    wm_drop_cache(win);
    unsigned pid = desktop_user_window_pid(win);
    if (!words || pmm_free_bytes() < words * sizeof(uint32_t) + 1024 * 1024 ||
        (pid && process_graphics_room(pid) < words * sizeof(uint32_t)))
        return false;
    win->surface = (uint32_t *)kmalloc(words * sizeof(uint32_t));
    if (!win->surface)
        return false;
    win->surface_words = words;
    if (pid)
        wm_account_graphics(pid);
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
        size_t off = fb_row_index(fb, y) * fb->width + visible.x;
        const uint32_t *src = win->surface + (size_t)sy * win->frame.w + sx;
        if (fb->buf_bpp == 16) {
            uint16_t *dst16 = (uint16_t *)fb->back + off;
            if (sy < 2 && win->type != CIEL_WIN_POPUP) {
                for (int i = 0; i < visible.w; i++)
                    if (!wm_is_top_corner_cut(sx + i, sy, win->frame.w))
                        dst16[i] = rgb565(src[i]);
            } else {
                for (int i = 0; i < visible.w; i++)
                    dst16[i] = rgb565(src[i]);
            }
        } else if (sy < 2 && win->type != CIEL_WIN_POPUP) {
            uint32_t *dst = fb->back + off;
            for (int i = 0; i < visible.w; i++)
                if (!wm_is_top_corner_cut(sx + i, sy, win->frame.w))
                    dst[i] = src[i];
        } else {
            memcpy(fb->back + off, src, (size_t)visible.w * sizeof(uint32_t));
        }
    }
    gfx_mark_dirty(visible.x, visible.y, visible.w, visible.h);
}
