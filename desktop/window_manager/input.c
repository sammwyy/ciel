#include "internal.h"
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop_shell.h>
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

window_t *wm_window_at(int x, int y)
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

bool wm_resize_preview(const window_t *win)
{
    return win == resizing && wm_tiled_client(win);
}

void wm_flush_drag(void)
{
    if (!pending_drag)
        return;
    pending_drag = false;
    rect_t space = wm_workspace();
    if (resizing) {
        rect_t old = resizing->frame;
        int w = CLAMP(resize_start_w + drag_x - resize_start_x,
                      WINDOW_MIN_W, space.w - MAX(0, old.x));
        int h = CLAMP(resize_start_h + drag_y - resize_start_y,
                      WINDOW_MIN_H, space.h - old.y);
        if (w == old.w && h == old.h)
            return;
        resizing->frame.w = w;
        resizing->frame.h = h;
        rect_t strips[4];
        unsigned n = rect_subtract(old, resizing->frame, strips);
        for (unsigned i = 0; i < n; i++)
            wm_expose(strips[i]);
        /* The rounded top-right corner may now reveal the window below. */
        if (w != old.w)
            wm_expose(rect_make(old.x + w - 2, old.y, 2, 2));
        wm_invalidate(resizing);
        if (!wm_resize_preview(resizing) && resizing->cls->on_resize)
            resizing->cls->on_resize(resizing, wm_client_rect(resizing));
        return;
    }
    rect_t old = dragging->frame;
    int nx = CLAMP(drag_x - drag_offset_x, -old.w + 80, space.w - 80);
    int ny = CLAMP(drag_y - drag_offset_y, 0, space.h - TITLEBAR_HEIGHT);
    if (nx == old.x && ny == old.y)
        return;
    last_title_window = NULL;
    wm_move(dragging, nx, ny);
}

bool wm_handle_mouse(const mouse_event_t *ev)
{
    if (dragging || resizing) {
        if (ev->moved) {
            frame_stats.merged_moves += pending_drag;
            pending_drag = true;
            drag_x = ev->x;
            drag_y = ev->y;
        }
        if (ev->released & MOUSE_LEFT) {
            wm_flush_drag();
            window_t *finish = resizing;
            if (finish)
                gfx_end_preview();
            dragging = resizing = NULL;
            if (finish && wm_tiled_client(finish) && finish->cls->on_resize &&
                (finish->frame.w != resize_start_w || finish->frame.h != resize_start_h)) {
                finish->cls->on_resize(finish, wm_client_rect(finish));
                wm_invalidate(finish);
            }
        }
        return true;
    }

    window_t *win = wm_window_at(ev->x, ev->y);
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
            wm_request_close(win);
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
            rect_t workspace = wm_workspace();
            if (wm_tiled_client(win) && wm_clean_top(win) && shell_workspace_clear() &&
                client.y + client.h <= workspace.y + workspace.h)
                gfx_begin_preview(client);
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
    wm_drag_forget(win);
    if (resizing == win)
        gfx_end_preview();
    if (dragging == win || resizing == win) {
        dragging = resizing = NULL;
        pending_drag = false;
    }
    if (last_title_window == win)
        last_title_window = NULL;
}
