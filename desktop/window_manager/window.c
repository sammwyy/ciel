/* Window manager.
 *
 * Windows are kept in a doubly linked z-order list (bottom first).  The
 * manager owns the frame - border, title bar, minimise and close buttons,
 * dragging - and delegates the client area to the application class.
 */

#include <ciel/arch.h>
#include <ciel/gfx.h>
#include <ciel/heap.h>
#include <ciel/kernel.h>
#include <ciel/memory_policy.h>
#include <ciel/mm.h>
#include <ciel/string.h>
#include <ciel/window_manager.h>

#define BUTTON_SIZE TITLEBAR_HEIGHT
#define BUTTON_GAP  0

static window_t *bottom_window;
static window_t *top_window;
static size_t    window_count;
static int       next_id = 1;
static bool      any_dirty;
static bool      full_redraw;

/* Rectangles uncovered by a moved/closed/minimised window, repainted from
 * the wallpaper up instead of the whole desktop. */
#define WM_MAX_EXPOSED 16
static rect_t exposed_rects[WM_MAX_EXPOSED];
static size_t exposed_count;

/* Last titlebar press, for double-click maximise. */
static window_t *last_title_window;
static uint64_t  last_title_click;
#define DOUBLE_CLICK_MS 450

/* Drag state */
static window_t *dragging;
static int       drag_offset_x, drag_offset_y;

/* Resize state: dragging the bottom-right grip. */
static window_t *resizing;
static int       resize_start_w, resize_start_h;
static int       resize_start_x, resize_start_y; /* mouse position at press */

rect_t wm_workspace(void)
{
    return rect_make(0, 0, gfx_width(), gfx_height() - TASKBAR_HEIGHT);
}

window_t *wm_bottom(void)
{
    return bottom_window;
}

window_t *wm_top(void)
{
    return top_window;
}

size_t wm_count(void)
{
    return window_count;
}

void wm_init(void)
{
    bottom_window = top_window = NULL;
    window_count              = 0;
    next_id                   = 1;
    any_dirty                 = true;
}

/* Geometry */

rect_t wm_client_rect(const window_t *win)
{
    return rect_make(win->frame.x + WINDOW_BORDER,
                     win->frame.y + TITLEBAR_HEIGHT,
                     win->frame.w - 2 * WINDOW_BORDER,
                     win->frame.h - TITLEBAR_HEIGHT - WINDOW_BORDER);
}

static rect_t close_button_rect(const window_t *win)
{
    return rect_make(win->frame.x + win->frame.w - BUTTON_SIZE - BUTTON_GAP,
                     win->frame.y + (TITLEBAR_HEIGHT - BUTTON_SIZE) / 2,
                     BUTTON_SIZE, BUTTON_SIZE);
}

static rect_t maximize_button_rect(const window_t *win)
{
    rect_t close = close_button_rect(win);
    return rect_make(close.x - BUTTON_SIZE - BUTTON_GAP, close.y,
                     BUTTON_SIZE, BUTTON_SIZE);
}

static rect_t minimize_button_rect(const window_t *win)
{
    rect_t maximize = maximize_button_rect(win);
    return rect_make(maximize.x - BUTTON_SIZE - BUTTON_GAP, maximize.y,
                     BUTTON_SIZE, BUTTON_SIZE);
}

static rect_t resize_grip_rect(const window_t *win)
{
    return rect_make(win->frame.x + win->frame.w - RESIZE_GRIP,
                     win->frame.y + win->frame.h - RESIZE_GRIP, RESIZE_GRIP,
                     RESIZE_GRIP);
}

static rect_t titlebar_rect(const window_t *win)
{
    return rect_make(win->frame.x, win->frame.y, win->frame.w,
                     TITLEBAR_HEIGHT);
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

static bool surface_resize(window_t *win)
{
    if (!memory_policy()->cache_windows)
        return false;
    size_t words = (size_t)MAX(0, win->frame.w) *
                   (size_t)MAX(0, win->frame.h);
    if (win->surface && win->surface_words == words)
        return true;
    if (win->surface)
        kfree(win->surface);
    win->surface = NULL;
    win->surface_words = 0;
    win->surface_valid = false;
    if (!words || pmm_free_bytes() < words * sizeof(uint32_t) + 1024 * 1024)
        return false;
    win->surface = (uint32_t *)kmalloc(words * sizeof(uint32_t));
    if (!win->surface)
        return false;
    win->surface_words = words;
    return true;
}

void wm_invalidate(window_t *win)
{
    if (!win)
        return;
    win->needs_redraw = true;
    any_dirty         = true;
}

void wm_invalidate_all(void)
{
    for (window_t *w = bottom_window; w; w = w->above)
        w->needs_redraw = true;
    any_dirty   = true;
    full_redraw = true;
}

bool wm_any_dirty(void)
{
    bool dirty = any_dirty;
    any_dirty  = false;
    for (window_t *w = bottom_window; w; w = w->above)
        if (w->needs_redraw)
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
static void wm_invalidate_rect(rect_t r)
{
    for (window_t *w = bottom_window; w; w = w->above)
        if (!w->minimized && rects_overlap(w->frame, r))
            w->needs_redraw = true;
    any_dirty = true;
}

/* Record that `r` is no longer covered by any window and needs repainting
 * from the wallpaper up. Falls back to a full repaint if too many small
 * regions pile up before the next frame is drawn. */
static void wm_expose(rect_t r)
{
    if (rect_empty(r))
        return;
    for (size_t i = 0; i < exposed_count; i++) {
        rect_t old = exposed_rects[i];
        if (r.x > old.x + old.w || old.x > r.x + r.w ||
            r.y > old.y + old.h || old.y > r.y + r.h)
            continue;
        int x0 = MIN(old.x, r.x);
        int y0 = MIN(old.y, r.y);
        int x1 = MAX(old.x + old.w, r.x + r.w);
        int y1 = MAX(old.y + old.h, r.y + r.h);
        exposed_rects[i] = rect_make(x0, y0, x1 - x0, y1 - y0);
        return;
    }
    if (exposed_count < WM_MAX_EXPOSED)
        exposed_rects[exposed_count++] = r;
    else
        full_redraw = true;
    any_dirty = true;
}

void wm_expose_rect(rect_t r)
{
    wm_expose(r);
    wm_invalidate_rect(r);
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
    /* The focused window is the topmost visible one. */
    for (window_t *w = top_window; w; w = w->below)
        if (!w->minimized)
            return w;
    return NULL;
}

void wm_focus(window_t *win)
{
    if (!win || win == wm_focused())
        return;
    win->minimized = false;
    unlink_window(win);
    push_to_top(win);
    wm_invalidate_all();
}

void wm_set_title(window_t *win, const char *title)
{
    strlcpy(win->title, title, sizeof(win->title));
    wm_invalidate(win);
}

void wm_toggle_minimize(window_t *win)
{
    if (!win)
        return;
    if (win->minimized) {
        win->desktop_hidden = false;
        wm_focus(win); /* restoring changes z-order: a full repaint is simplest */
    } else {
        rect_t old     = win->frame;
        win->minimized = true;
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
    }
}

void wm_toggle_maximize(window_t *win)
{
    if (!win)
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
    if (!win)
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
    if (!win || !side)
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
        any_visible |= !w->minimized;
    /* Restore walks bottom to top so the stacking order is preserved; each
     * wm_focus() lifts its window above the ones restored before it. */
    window_t *next;
    for (window_t *w = bottom_window; w; w = next) {
        next = w->above;
        if (any_visible && !w->minimized) {
            w->minimized = true;
            w->desktop_hidden = true;
        }
    }
    if (any_visible) {
        wm_invalidate_all();
        return;
    }
    window_t *order[32];
    size_t count = 0;
    for (window_t *w = bottom_window; w && count < ARRAY_SIZE(order); w = w->above)
        if (w->desktop_hidden)
            order[count++] = w;
    for (size_t i = 0; i < count; i++) {
        order[i]->desktop_hidden = false;
        wm_focus(order[i]);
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
    win->cls      = cls;
    win->frame    = rect_make(48 + step, 40 + step,
                              MIN(width, space.w), MIN(height, space.h));

    if (win->frame.x + win->frame.w > space.w)
        win->frame.x = MAX(0, space.w - win->frame.w);
    if (win->frame.y + win->frame.h > space.h)
        win->frame.y = MAX(0, space.h - win->frame.h);
    strlcpy(win->title, title, sizeof(win->title));

    push_to_top(win);
    window_count++;

    if (cls->on_open)
        cls->on_open(win, arg);

    wm_invalidate_all();
    klog("[wm  ] opened window %d '%s' (%dx%d)\n", win->id, win->title,
         win->frame.w, win->frame.h);
    return win;
}

void wm_close(window_t *win)
{
    if (!win)
        return;
    if (dragging == win)
        dragging = NULL;
    if (last_title_window == win)
        last_title_window = NULL;
    if (resizing == win)
        resizing = NULL;
    if (win->cls->on_close)
        win->cls->on_close(win);

    rect_t old = win->frame;
    unlink_window(win);
    window_count--;
    if (win->surface)
        kfree(win->surface);
    klog("[wm  ] closed window %d '%s'\n", win->id, win->title);
    kfree(win);

    wm_expose(old);
    wm_invalidate_rect(old);
}

/* Drawing */

static bool is_top_corner_cut(int sx, int sy, int w)
{
    if (sy == 0)
        return sx < 2 || sx >= w - 2;
    if (sy == 1)
        return sx == 0 || sx == w - 1;
    return false;
}

static void draw_button_glyph(rect_t r, bool close_button, color_t color)
{
    int cx = r.x + r.w / 2;
    int cy = r.y + r.h / 2;

    if (close_button) {
        for (int i = -4; i <= 4; i++) {
            gfx_pixel(cx + i, cy + i, color);
            gfx_pixel(cx + i, cy - i, color);
            if (i < 4) {
                gfx_pixel(cx + i + 1, cy + i, color);
                gfx_pixel(cx + i + 1, cy - i, color);
            }
        }
    } else {
        gfx_fill_rect(cx - 4, cy + 3, 9, 2, color);
    }
}

static void draw_maximize_glyph(rect_t r, color_t color)
{
    int bx = r.x + r.w / 2 - 4;
    int by = r.y + r.h / 2 - 4;
    gfx_rect(bx, by, 9, 9, color);
    gfx_hline(bx, by + 1, 9, color);
}

void wm_draw_window(window_t *win, rect_t damage)
{
    if (!win || win->minimized)
        return;

    bool    focused = (win == wm_focused());
    int     fx      = win->frame.x;
    int     fy      = win->frame.y;
    int     fw      = win->frame.w;
    int     fh      = win->frame.h;
    color_t border  = focused ? RGB(0x2f, 0x4b, 0x82) : RGB(0x76, 0x89, 0xa5);
    color_t inner   = focused ? RGB(0xbd, 0xd3, 0xee) : RGB(0xe2, 0xe8, 0xf2);

    /* Only a cached window needs a complete new snapshot. Direct rendering
     * must not overwrite higher windows outside the damaged rectangle. */
    bool cache = surface_resize(win);
    gfx_clip_reset();
    gfx_clip_push(cache ? win->frame : rect_intersect(win->frame, damage));

    /* Body frame */
    gfx_fill_rect(fx, fy + TITLEBAR_HEIGHT, fw, fh - TITLEBAR_HEIGHT,
                  COLOR_WINDOW_BG);

    /* Glossy early-2000s titlebar with subtly rounded top corners */
    int gloss_h = 8;
    if (focused) {
        gfx_gradient_v(fx, fy + 2, fw, gloss_h,
                       RGB(0x88, 0xa8, 0xdc), RGB(0x58, 0x7b, 0xb6));
        gfx_gradient_v(fx, fy + 2 + gloss_h, fw,
                       TITLEBAR_HEIGHT - 2 - gloss_h,
                       RGB(0x46, 0x67, 0xa4), RGB(0x5e, 0x80, 0xbc));
        gfx_hline(fx + 2, fy + 1, fw - 4, RGB(0xba, 0xd2, 0xf4));
        gfx_hline(fx + 2, fy, fw - 4, border);
    } else {
        gfx_gradient_v(fx, fy + 2, fw, gloss_h,
                       RGB(0xd4, 0xde, 0xec), RGB(0xb4, 0xc3, 0xd8));
        gfx_gradient_v(fx, fy + 2 + gloss_h, fw,
                       TITLEBAR_HEIGHT - 2 - gloss_h,
                       RGB(0xa6, 0xb7, 0xcf), RGB(0xb8, 0xc7, 0xdc));
        gfx_hline(fx + 2, fy + 1, fw - 4, RGB(0xee, 0xf4, 0xfc));
        gfx_hline(fx + 2, fy, fw - 4, border);
    }

    /* Rounded corner edge pixels */
    gfx_pixel(fx + 1, fy + 1, border);
    gfx_pixel(fx + fw - 2, fy + 1, border);

    /* Side and bottom borders with crisp 1px inner light bevel */
    gfx_vline(fx, fy + 2, fh - 2, border);
    gfx_vline(fx + fw - 1, fy + 2, fh - 2, border);
    gfx_hline(fx, fy + fh - 1, fw, border);
    gfx_vline(fx + 1, fy + TITLEBAR_HEIGHT, fh - TITLEBAR_HEIGHT - 1, inner);
    gfx_vline(fx + fw - 2, fy + TITLEBAR_HEIGHT, fh - TITLEBAR_HEIGHT - 1,
              inner);
    gfx_hline(fx + 1, fy + fh - 2, fw - 2, inner);
    gfx_hline(fx + 1, fy + TITLEBAR_HEIGHT - 1, fw - 2,
              focused ? RGB(0x30, 0x4c, 0x82) : border);

    /* Center the caption in the frame, independently of the controls. */
    rect_t title_area = rect_make(fx + 26, fy, fw - 26 - 3 * BUTTON_SIZE - 4,
                                  TITLEBAR_HEIGHT);
    if (win->icon_name)
        widget_icon_name(fx + 6, fy + (TITLEBAR_HEIGHT - 16) / 2, 16,
                         win->icon_name);
    gfx_clip_push(title_area);
    int title_x = fx + (fw - gfx_text_width(win->title)) / 2;
    int title_y = fy + (TITLEBAR_HEIGHT - FONT_H) / 2;
    if (focused)
        gfx_text(title_x + 1, title_y + 1, win->title, RGB(0x1e, 0x33, 0x5c));
    gfx_text(title_x, title_y, win->title,
             focused ? RGB(0xff, 0xff, 0xff) : RGB(0xec, 0xf1, 0xf8));
    gfx_clip_pop();

    /* Minimalist flat early-2000s caption buttons like ref.png */
    rect_t  close = close_button_rect(win);
    rect_t  mini  = minimize_button_rect(win);
    rect_t  maxi  = maximize_button_rect(win);
    color_t glyph = focused ? RGB(0xff, 0xff, 0xff) : RGB(0xe2, 0xe9, 0xf4);
    draw_maximize_glyph(maxi, glyph);
    draw_button_glyph(close, true, glyph);
    draw_button_glyph(mini, false, glyph);

    /* Client area */
    rect_t client = wm_client_rect(win);
    gfx_clip_push(client);
    if (win->cls->on_draw)
        win->cls->on_draw(win, client);
    gfx_clip_pop();

    /* Resize grip: 3x3 diagonal dot triangle in bottom-right corner */
    rect_t  grip = resize_grip_rect(win);
    color_t dot  = focused ? RGB(0x6e, 0x82, 0xa0) : COLOR_BORDER;
    for (int row = 0; row < 3; row++)
        for (int col = 0; col <= row; col++)
            gfx_fill_rect(grip.x + grip.w - 5 - col * 4,
                          grip.y + grip.h - 5 - (2 - row) * 4, 2, 2, dot);

    gfx_clip_pop();
    gfx_clip_reset();

    if (cache) {
        const fb_info_t *fb = gfx_info();
        rect_t visible = rect_intersect(
            win->frame, rect_make(0, 0, fb->width, fb->height));
        for (int y = visible.y; y < visible.y + visible.h; y++) {
            int sy = y - win->frame.y;
            int sx = visible.x - win->frame.x;
            memcpy(win->surface + (size_t)sy * win->frame.w + sx,
                   fb->back + (size_t)y * fb->width + visible.x,
                   (size_t)visible.w * sizeof(uint32_t));
        }
        win->surface_valid = true;
    }
    win->needs_redraw = false;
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
                if (!is_top_corner_cut(sx + i, sy, win->frame.w))
                    dst[i] = src[i];
        } else {
            memcpy(fb->back + (size_t)y * fb->width + visible.x,
                   win->surface + (size_t)sy * win->frame.w + sx,
                   (size_t)visible.w * sizeof(uint32_t));
        }
    }
    gfx_mark_dirty(visible.x, visible.y, visible.w, visible.h);
}

/* Event routing */

bool wm_handle_key(const key_event_t *ev)
{
    window_t *win = wm_focused();
    if (!win)
        return false;
    if (win->cls->on_key && win->cls->on_key(win, ev))
        return true;
    return false;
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

static window_t *window_at(int x, int y)
{
    for (window_t *w = top_window; w; w = w->below)
        if (!w->minimized && rect_contains(w->frame, x, y))
            return w;
    return NULL;
}

bool wm_handle_mouse(const mouse_event_t *ev)
{
    /* An in-progress drag owns the mouse until the button is released. */
    if (dragging) {
        if (ev->released & MOUSE_LEFT) {
            dragging = NULL;
            return true;
        }
        rect_t space = wm_workspace();
        int    nx    = ev->x - drag_offset_x;
        int    ny    = ev->y - drag_offset_y;
        nx = CLAMP(nx, -dragging->frame.w + 80, space.w - 80);
        ny = CLAMP(ny, 0, space.h - TITLEBAR_HEIGHT);
        if (nx != dragging->frame.x || ny != dragging->frame.y) {
            rect_t old        = dragging->frame;
            dragging->frame.x = nx;
            dragging->frame.y = ny;
            wm_expose(old);
            wm_expose(dragging->frame);
            wm_invalidate_rect(old);
            /* The window contents did not change; use its cached surface. */
            dragging->needs_redraw = false;
        }
        return true;
    }

    /* Likewise for an in-progress resize. */
    if (resizing) {
        if (ev->released & MOUSE_LEFT) {
            resizing = NULL;
            return true;
        }
        rect_t space = wm_workspace();
        int nw = resize_start_w + (ev->x - resize_start_x);
        int nh = resize_start_h + (ev->y - resize_start_y);
        nw = CLAMP(nw, WINDOW_MIN_W, space.w - resizing->frame.x);
        nh = CLAMP(nh, WINDOW_MIN_H, space.h - resizing->frame.y);
        if (nw != resizing->frame.w || nh != resizing->frame.h) {
            rect_t old        = resizing->frame;
            resizing->frame.w = nw;
            resizing->frame.h = nh;
            wm_expose(old);
            wm_invalidate_rect(old);
            wm_invalidate(resizing);
            if (resizing->cls->on_resize)
                resizing->cls->on_resize(resizing, wm_client_rect(resizing));
        }
        return true;
    }

    window_t *win = window_at(ev->x, ev->y);
    if (!win)
        return false;

    if (ev->pressed & MOUSE_LEFT) {
        if (win != wm_focused())
            wm_focus(win);

        if (rect_contains(close_button_rect(win), ev->x, ev->y)) {
            wm_close(win);
            return true;
        }
        if (rect_contains(maximize_button_rect(win), ev->x, ev->y)) {
            wm_toggle_maximize(win);
            return true;
        }
        if (rect_contains(minimize_button_rect(win), ev->x, ev->y)) {
            wm_toggle_minimize(win);
            return true;
        }
        if (rect_contains(resize_grip_rect(win), ev->x, ev->y)) {
            resizing       = win;
            resize_start_w = win->frame.w;
            resize_start_h = win->frame.h;
            resize_start_x = ev->x;
            resize_start_y = ev->y;
            return true;
        }
        if (rect_contains(titlebar_rect(win), ev->x, ev->y)) {
            uint64_t now = timer_ticks();
            if (last_title_window == win &&
                now - last_title_click < DOUBLE_CLICK_MS) {
                last_title_window = NULL;
                wm_toggle_maximize(win);
                return true;
            }
            last_title_window = win;
            last_title_click  = now;
            if (win->maximized) {
                /* Dragging a maximised window restores it under the
                 * cursor, keeping the grab point proportional. */
                rect_t restored = win->restore_frame;
                int offset = (ev->x - win->frame.x) * restored.w /
                             MAX(1, win->frame.w);
                restored.x = ev->x - offset;
                restored.y = MAX(0, ev->y - TITLEBAR_HEIGHT / 2);
                win->frame = restored;
                win->maximized = false;
                if (win->cls->on_resize)
                    win->cls->on_resize(win, wm_client_rect(win));
                wm_invalidate_all();
            }
            dragging      = win;
            drag_offset_x = ev->x - win->frame.x;
            drag_offset_y = ev->y - win->frame.y;
            return true;
        }
    }

    rect_t client = wm_client_rect(win);
    if (rect_contains(client, ev->x, ev->y) && win->cls->on_mouse)
        return win->cls->on_mouse(win, ev, ev->x - client.x, ev->y - client.y);

    return true; /* the click landed on the frame: consume it */
}
