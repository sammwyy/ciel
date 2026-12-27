#include "internal.h"
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/user_window.h>

/* Last titlebar press, for double-click maximise. */
static window_t *last_title_window;
static uint64_t  last_title_click;
#define DOUBLE_CLICK_MS 450

/* Drag state */
static window_t *dragging;
static int       drag_offset_x, drag_offset_y;
static int       drag_x, drag_y;
static bool      pending_drag;

/* Resize state: dragging the bottom-right grip. */
static window_t *resizing;
static int       resize_start_w, resize_start_h;
static int       resize_start_x, resize_start_y; /* mouse position at press */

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

static window_t *window_at(int x, int y)
{
    for (window_t *w = wm_top(); w; w = w->below)
        if (!w->minimized && !w->awaiting_frame && rect_contains(w->frame, x, y))
            return w;
    return NULL;
}

bool wm_pointer_captured(void)
{
    return dragging || resizing;
}

void wm_flush_drag(void)
{
    if (!pending_drag)
        return;
    pending_drag = false;
    rect_t space = wm_workspace(), old = dragging->frame;
    int nx = CLAMP(drag_x - drag_offset_x, -old.w + 80, space.w - 80);
    int ny = CLAMP(drag_y - drag_offset_y, 0, space.h - TITLEBAR_HEIGHT);
    if (nx == old.x && ny == old.y)
        return;
    last_title_window = NULL;
    dragging->frame.x = nx;
    dragging->frame.y = ny;
    /* Only expose the difference from the last displayed position. */
    rect_t r = rect_intersect(old, dragging->frame);
    if (rect_empty(r))
        wm_expose(old);
    else {
        wm_expose(rect_make(old.x, old.y, old.w, r.y - old.y));
        wm_expose(rect_make(old.x, r.y + r.h, old.w, old.y + old.h - r.y - r.h));
        wm_expose(rect_make(old.x, r.y, r.x - old.x, r.h));
        wm_expose(rect_make(r.x + r.w, r.y, old.x + old.w - r.x - r.w, r.h));
    }
    wm_expose(rect_make(nx, ny, 2, 2));
    wm_expose(rect_make(nx + old.w - 2, ny, 2, 2));
    wm_invalidate(dragging);
}

bool wm_handle_mouse(const mouse_event_t *ev)
{
    if (dragging) {
        if (ev->moved) {
            frame_stats.merged_moves += pending_drag;
            pending_drag = true;
            drag_x = ev->x;
            drag_y = ev->y;
        }
        if (ev->released & MOUSE_LEFT) {
            wm_flush_drag();
            dragging = NULL;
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
    rect_t client = win ? wm_client_rect(win) : rect_make(0, 0, 0, 0);
    bool in_client = win && rect_contains(client, ev->x, ev->y);
    desktop_pointer_target(in_client ? win : NULL, ev->x - client.x,
                           ev->y - client.y, ev->pressed != 0);
    if (!win)
        return false;

    if (ev->pressed & MOUSE_LEFT) {
        if (win != wm_focused())
            wm_focus(win);

        if (rect_contains(wm_close_button_rect(win), ev->x, ev->y)) {
            wm_close(win);
            return true;
        }
        if (rect_contains(wm_maximize_button_rect(win), ev->x, ev->y)) {
            wm_toggle_maximize(win);
            return true;
        }
        if (rect_contains(wm_minimize_button_rect(win), ev->x, ev->y)) {
            wm_toggle_minimize(win);
            return true;
        }
        if (rect_contains(wm_resize_grip_rect(win), ev->x, ev->y)) {
            resizing       = win;
            resize_start_w = win->frame.w;
            resize_start_h = win->frame.h;
            resize_start_x = ev->x;
            resize_start_y = ev->y;
            return true;
        }
        if (rect_contains(wm_titlebar_rect(win), ev->x, ev->y)) {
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

    if (in_client && win->cls->on_mouse)
        return win->cls->on_mouse(win, ev, ev->x - client.x, ev->y - client.y);

    return true; /* the click landed on the frame: consume it */
}

void wm_forget_window(window_t *win)
{
    if (dragging == win) {
        dragging = NULL;
        pending_drag = false;
    }
    if (last_title_window == win)
        last_title_window = NULL;
    if (resizing == win)
        resizing = NULL;
}
