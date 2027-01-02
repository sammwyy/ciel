#include "internal.h"
#include <ciel/preferences.h>
#include <ciel/compositor.h>
#include <ciel/mm/heap.h>
#include <ciel/lib/string.h>

static window_t *bottom_window;
static window_t *top_window;
static window_t *order_head;
static window_t *order_tail;
static size_t    window_count;
static int       next_id = 1;
static unsigned  current_workspace;
static int       taskbar_reserved = TASKBAR_HEIGHT;
static bool      any_dirty;
static bool      full_redraw;

/* Rectangles uncovered by a moved/closed/minimised window, repainted from
 * the wallpaper up instead of the whole desktop. */
#define WM_MAX_EXPOSED 16
static rect_t exposed_rects[WM_MAX_EXPOSED];
static size_t exposed_count;

void wm_set_taskbar_reserved(int height)
{
    if (height < 0)
        height = 0;
    if (height == taskbar_reserved)
        return;
    taskbar_reserved = height;
    rect_t space = wm_workspace();
    for (window_t *w = bottom_window; w; w = w->above) {
        if (w->maximized && w->type == CIEL_WIN_NORMAL) {
            if (w->frame.w == space.w)
                w->frame = space;
            else
                w->frame.h = space.h;
            if (w->cls->on_resize)
                w->cls->on_resize(w, wm_client_rect(w));
        }
    }
    wm_invalidate_all();
}

rect_t wm_workspace(void)
{
    return rect_make(0, 0, gfx_width(), MAX(120, gfx_height() - taskbar_reserved));
}

window_t *wm_bottom(void)
{
    return bottom_window;
}

window_t *wm_top(void)
{
    return top_window;
}

window_t *wm_order_first(void)
{
    return order_head;
}

size_t wm_count(void)
{
    return window_count;
}

void wm_init(void)
{
    bottom_window = top_window = NULL;
    order_head = order_tail   = NULL;
    window_count              = 0;
    next_id                   = 1;
    current_workspace         = 0;
    taskbar_reserved          = TASKBAR_HEIGHT;
    exposed_count             = 0;
    any_dirty                 = true;
}

/* List handling */

static void unlink_window(window_t *win)
{
    if (win->below)
        win->below->above = win->above;
    else
        bottom_window = win->above;
    if (win->above)
        win->above->below = win->below;
    else
        top_window = win->below;
    win->above = win->below = NULL;
}

static void push_to_top(window_t *win)
{
    win->below = top_window;
    win->above = NULL;
    if (top_window)
        top_window->above = win;
    top_window = win;
    if (!bottom_window)
        bottom_window = win;
}

static void insert_in_layer(window_t *win)
{
    /* Maintain strict z-order tiers: NORMAL < DIALOG < POPUP. */
    window_t *above = NULL;
    for (window_t *w = top_window; w; w = w->below) {
        if (w->type > win->type)
            above = w;
        else
            break;
    }
    if (!above) {
        push_to_top(win);
        return;
    }
    window_t *below = above->below;
    win->above = above;
    win->below = below;
    above->below = win;
    if (below)
        below->above = win;
    else
        bottom_window = win;
}

bool wm_on_workspace(const window_t *win)
{
    return win && (win->type == CIEL_WIN_POPUP || win->workspace == current_workspace);
}

unsigned wm_workspace_index(void)
{
    return current_workspace;
}

bool wm_workspace_has_windows(unsigned index)
{
    if (index >= WM_WORKSPACES)
        return false;
    for (window_t *w = bottom_window; w; w = w->above)
        if (w->type != CIEL_WIN_POPUP && w->workspace == index)
            return true;
    return false;
}

void wm_workspace_switch(unsigned index)
{
    if (index >= WM_WORKSPACES || index == current_workspace)
        return;
    current_workspace = index;
    wm_invalidate_all();
}

void wm_window_move_workspace(window_t *win, unsigned index)
{
    if (!win || index >= WM_WORKSPACES || win->type == CIEL_WIN_POPUP)
        return;
    if (win->workspace == index)
        return;
    win->workspace = (uint8_t)index;
    wm_invalidate_all();
}

bool wm_in_taskbar(const window_t *win)
{
    if (!win || win->type == CIEL_WIN_POPUP)
        return false;
    if (preferences_taskbar()->flags & CIEL_TB_FLAG_SHOW_ALL_WS)
        return true;
    return wm_on_workspace(win);
}

size_t wm_taskbar_count(void)
{
    size_t n = 0;
    for (window_t *w = bottom_window; w; w = w->above)
        if (wm_in_taskbar(w))
            n++;
    return n;
}

void wm_set_type(window_t *win, uint8_t type)
{
    if (!win || type > CIEL_WIN_POPUP)
        return;
    if (type != CIEL_WIN_NORMAL) {
        if (win->maximized) {
            win->frame = win->restore_frame;
            win->maximized = false;
        }
        win->minimized = false;
        win->desktop_hidden = false;
    }
    win->type = type;
    unlink_window(win);
    insert_in_layer(win);
    wm_invalidate_all();
}

void wm_invalidate(window_t *win)
{
    if (!win)
        return;
    win->preserved = (rect_t){0};
    win->needs_redraw = true;
    any_dirty         = true;
}

void wm_invalidate_all(void)
{
    for (window_t *w = bottom_window; w; w = w->above)
        wm_invalidate(w);
    any_dirty   = true;
    full_redraw = true;
}

static rect_t fit_frame(rect_t r, rect_t space)
{
    r.w = MIN(r.w, space.w);
    r.h = MIN(r.h, space.h);
    r.x = CLAMP(r.x, 0, space.w - r.w);
    r.y = CLAMP(r.y, 0, space.h - r.h);
    return r;
}

void wm_display_changed(void)
{
    bool drop = gfx_info()->band_h > 0;
    rect_t space = wm_workspace();
    exposed_count = 0;
    for (window_t *w = bottom_window; w; w = w->above) {
        if (drop && w->surface)
            wm_drop_cache(w);
        rect_t old = w->frame;
        w->restore_frame = fit_frame(w->restore_frame, space);
        w->frame = w->maximized ? space : fit_frame(old, space);
        if ((old.w != w->frame.w || old.h != w->frame.h) && w->cls->on_resize)
            w->cls->on_resize(w, wm_client_rect(w));
    }
    wm_invalidate_all();
}

bool wm_any_dirty(void)
{
    bool dirty = any_dirty;
    any_dirty  = false;
    for (window_t *w = bottom_window; w; w = w->above)
        if (w->needs_redraw && !w->minimized && !w->awaiting_frame)
            dirty = true;
    return dirty;
}

bool wm_take_full_redraw(void)
{
    bool full   = full_redraw;
    full_redraw = false;
    return full;
}

static bool rects_overlap(rect_t a, rect_t b)
{
    return !rect_empty(rect_intersect(a, b));
}

/* Mark every window overlapping `r` dirty, without forcing a full repaint. */
void wm_invalidate_rect(rect_t r)
{
    for (window_t *w = bottom_window; w; w = w->above)
        if (!w->minimized && rects_overlap(w->frame, r))
            wm_invalidate(w);
    any_dirty = true;
}

/* Record that `r` is no longer covered by any window and needs repainting
 * from the wallpaper up. Falls back to a full repaint if too many small
 * regions pile up before the next frame is drawn. */
void wm_expose(rect_t r)
{
    if (rect_empty(r))
        return;
    any_dirty = true;
    for (size_t i = 0; i < exposed_count; i++) {
        rect_t old = exposed_rects[i];
        if (r.x > old.x + old.w || old.x > r.x + r.w ||
            r.y > old.y + old.h || old.y > r.y + r.h)
            continue;
        int x0 = MIN(old.x, r.x);
        int y0 = MIN(old.y, r.y);
        int x1 = MAX(old.x + old.w, r.x + r.w);
        int y1 = MAX(old.y + old.h, r.y + r.h);
        /* Avoid expanding two thin perpendicular strips to a window-sized
         * repaint, particularly during diagonal drags. */
        if ((x1 - x0) * (y1 - y0) > old.w * old.h + r.w * r.h)
            continue;
        exposed_rects[i] = rect_make(x0, y0, x1 - x0, y1 - y0);
        return;
    }
    if (exposed_count < WM_MAX_EXPOSED)
        exposed_rects[exposed_count++] = r;
    else
        full_redraw = true;
}

void wm_expose_rect(rect_t r)
{
    wm_expose(r);
}

bool wm_clean_top(const window_t *win)
{
    return win == top_window && !win->needs_redraw && !win->minimized &&
           !win->awaiting_frame && !full_redraw && !exposed_count;
}

void wm_move(window_t *win, int x, int y)
{
    rect_t old = win->frame, keep = {0};
    /* Only a clean top window is guaranteed to match the back buffer.
     * Pending client damage is still expressed in the old coordinates. */
    if (wm_clean_top(win)) {
        keep = compositor_move_window(old, x - old.x, y - old.y);
        if (rect_empty(keep)) {
            rect_t solid = wm_solid_content(win);
            rect_t moved = rect_make(solid.x + x - old.x, solid.y + y - old.y, solid.w, solid.h);
            keep = rect_intersect(solid, moved);
        }
    }
    win->frame.x = x;
    win->frame.y = y;
    wm_invalidate(win);
    if (keep.w * keep.h > old.w * old.h / 5)
        win->preserved = keep;
    rect_t strips[4];
    unsigned n = rect_subtract(old, win->frame, strips);
    for (unsigned i = 0; i < n; i++)
        wm_expose(strips[i]);
    wm_expose(rect_make(x, y, 2, 2));
    wm_expose(rect_make(x + old.w - 2, y, 2, 2));
}

size_t wm_take_exposed(rect_t *out, size_t max)
{
    size_t n = exposed_count < max ? exposed_count : max;
    for (size_t i = 0; i < n; i++)
        out[i] = exposed_rects[i];
    exposed_count = 0;
    return n;
}

window_t *wm_focused(void)
{
    /* The focused window is the topmost visible one on the active workspace. */
    for (window_t *w = top_window; w; w = w->below)
        if (!w->minimized && wm_on_workspace(w))
            return w;
    return NULL;
}

void wm_focus(window_t *win)
{
    if (!win)
        return;
    if (win->type != CIEL_WIN_POPUP && win->workspace != current_workspace)
        current_workspace = win->workspace;
    if (win == wm_focused())
        return;
    win->minimized = false;
    unlink_window(win);
    insert_in_layer(win);
    wm_invalidate_all();
}

void wm_set_title(window_t *win, const char *title)
{
    strlcpy(win->title, title, sizeof(win->title));
    wm_invalidate(win);
}

void wm_toggle_minimize(window_t *win)
{
    if (!win || win->type != CIEL_WIN_NORMAL)
        return;
    if (win->minimized) {
        win->desktop_hidden = false;
        wm_focus(win); /* restoring changes z-order: a full repaint is simplest */
    } else {
        rect_t old     = win->frame;
        win->minimized = true;
        wm_drop_cache(win);
        /* Drop it to the bottom so the next window gets focus. */
        unlink_window(win);
        win->above = bottom_window;
        win->below = NULL;
        if (bottom_window)
            bottom_window->below = win;
        bottom_window = win;
        if (!top_window)
            top_window = win;
        wm_expose(old);
        wm_invalidate_rect(old);
        wm_invalidate(wm_focused());
    }
}

void wm_toggle_maximize(window_t *win)
{
    if (!win || win->type != CIEL_WIN_NORMAL)
        return;
    if (win->maximized) {
        win->frame = win->restore_frame;
        win->maximized = false;
    } else {
        win->restore_frame = win->frame;
        win->frame = wm_workspace();
        win->maximized = true;
    }
    if (win->cls->on_resize)
        win->cls->on_resize(win, wm_client_rect(win));
    wm_invalidate_all();
}

void wm_maximize(window_t *win)
{
    if (!win || win->type != CIEL_WIN_NORMAL)
        return;
    rect_t space = wm_workspace();
    if (!win->maximized)
        win->restore_frame = win->frame;
    if (win->maximized && win->frame.w == space.w && win->frame.h == space.h)
        return;
    win->frame = space;
    win->maximized = true;
    if (win->cls->on_resize)
        win->cls->on_resize(win, wm_client_rect(win));
    wm_invalidate_all();
}

void wm_snap(window_t *win, int side)
{
    if (!win || !side || win->type != CIEL_WIN_NORMAL)
        return;
    rect_t space = wm_workspace();
    if (!win->maximized)
        win->restore_frame = win->frame;
    int half = space.w / 2;
    win->frame = rect_make(side < 0 ? 0 : half, 0,
                           side < 0 ? half : space.w - half, space.h);
    win->maximized = true;
    if (win->cls->on_resize)
        win->cls->on_resize(win, wm_client_rect(win));
    wm_invalidate_all();
}

void wm_show_desktop(void)
{
    bool any_visible = false;
    for (window_t *w = bottom_window; w; w = w->above)
        if (w->type == CIEL_WIN_NORMAL && wm_on_workspace(w))
            any_visible |= !w->minimized;
    /* Keep the stacking order intact; focus follows the top visible window. */
    for (window_t *w = bottom_window; w; w = w->above) {
        if (w->type != CIEL_WIN_NORMAL || !wm_on_workspace(w))
            continue;
        if (any_visible && !w->minimized) {
            w->minimized = true;
            w->desktop_hidden = true;
        } else if (!any_visible && w->desktop_hidden) {
            w->minimized = false;
            w->desktop_hidden = false;
        }
    }
    wm_invalidate_all();
}

window_t *wm_open(const app_class_t *cls, int width, int height,
                  const char *title, const char *arg)
{
    window_t *win = kcalloc(1, sizeof(window_t));
    if (!win) {
        klog("[wm  ] out of memory opening '%s'\n", title);
        return NULL;
    }

    rect_t space = wm_workspace();
    int    step   = (int)(window_count % 6) * 26;
    win->id       = next_id++;
    win->workspace = (uint8_t)current_workspace;
    win->cls      = cls;
    win->frame    = rect_make(48 + step, 40 + step,
                              MIN(width, space.w), MIN(height, space.h));

    if (win->frame.x + win->frame.w > space.w)
        win->frame.x = MAX(0, space.w - win->frame.w);
    if (win->frame.y + win->frame.h > space.h)
        win->frame.y = MAX(0, space.h - win->frame.h);
    strlcpy(win->title, title, sizeof(win->title));

    wm_invalidate(wm_focused());
    insert_in_layer(win);
    win->order_prev = order_tail;
    win->order_next = NULL;
    if (order_tail)
        order_tail->order_next = win;
    else
        order_head = win;
    order_tail = win;
    window_count++;

    if (cls->on_open)
        cls->on_open(win, arg);

    wm_invalidate(win);
    klog("[wm  ] opened window %d '%s' (%dx%d)\n", win->id, win->title,
         win->frame.w, win->frame.h);
    return win;
}

void wm_close(window_t *win)
{
    if (!win)
        return;
    wm_forget_window(win);

    if (win->cls->on_close)
        win->cls->on_close(win);

    rect_t old = win->frame;
    bool focused = win == wm_focused();
    bool visible = !win->awaiting_frame && !win->minimized;
    unlink_window(win);
    if (win->order_prev)
        win->order_prev->order_next = win->order_next;
    else
        order_head = win->order_next;
    if (win->order_next)
        win->order_next->order_prev = win->order_prev;
    else
        order_tail = win->order_prev;
    window_count--;
    if (win->surface)
        kfree(win->surface);
    klog("[wm  ] closed window %d '%s'\n", win->id, win->title);
    kfree(win);

    if (visible)
        wm_expose(old);
    if (focused)
        wm_invalidate(wm_focused());
}

void wm_cycle_focus(void)
{
    if (window_count < 2)
        return;
    /* Move the current top window to the bottom, then focus the new top. */
    window_t *current = wm_focused();
    if (!current)
        return;
    unlink_window(current);
    current->above = bottom_window;
    current->below = NULL;
    if (bottom_window)
        bottom_window->below = current;
    bottom_window = current;
    if (!top_window)
        top_window = current;

    window_t *next = wm_focused();
    if (next)
        next->minimized = false;
    wm_invalidate_all();
}
