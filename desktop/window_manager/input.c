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
static int       snap_zone; /* -1 left, 1 right, 2 maximize, 0 none */

/* Resize state: dragging any edge or corner. */
static window_t *resizing;
static rect_t    resize_start_frame;
static int       resize_start_x, resize_start_y; /* mouse position at press */
static unsigned  resize_edges;
static bool      resize_preview_active;

static wm_cursor_t cursor_for_edges(unsigned edges)
{
    bool h = (edges & 3u) != 0;
    bool v = (edges & 12u) != 0;
    if (h && v)
        return ((edges & 1u) && (edges & 4u)) || ((edges & 2u) && (edges & 8u))
                   ? WM_CURSOR_NWSE : WM_CURSOR_NESW;
    if (h)
        return WM_CURSOR_EW;
    if (v)
        return WM_CURSOR_NS;
    return WM_CURSOR_ARROW;
}

static rect_t snap_rect_for(int zone)
{
    rect_t space = wm_workspace();
    if (zone == -1)
        return rect_make(0, 0, space.w / 2, space.h);
    if (zone == 1)
        return rect_make(space.w / 2, 0, space.w - space.w / 2, space.h);
    if (zone == 2)
        return space;
    return rect_make(0, 0, 0, 0);
}

rect_t wm_snap_preview_rect(void)
{
    return dragging && snap_zone ? snap_rect_for(snap_zone) : rect_make(0, 0, 0, 0);
}

static void set_snap_zone(int next)
{
    if (next == snap_zone)
        return;
    if (snap_zone)
        wm_expose(snap_rect_for(snap_zone));
    snap_zone = next;
    if (snap_zone)
        wm_expose(snap_rect_for(snap_zone));
}

wm_cursor_t wm_cursor_at(int x, int y)
{
    if (resizing)
        return cursor_for_edges(resize_edges);
    if (dragging)
        return WM_CURSOR_MOVE;
    if (!shell_workspace_clear())
        return WM_CURSOR_ARROW;
    window_t *win = wm_window_at(x, y);
    if (!win)
        return WM_CURSOR_ARROW;
    return cursor_for_edges(wm_resize_edges_at(win, x, y));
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

window_t *wm_window_at(int x, int y)
{
    for (window_t *w = wm_top(); w; w = w->below)
        if (!w->minimized && !w->awaiting_frame && wm_on_workspace(w) &&
            rect_contains(w->frame, x, y))
            return w;
    return NULL;
}

bool wm_pointer_captured(void)
{
    return dragging || resizing;
}

bool wm_resize_preview(const window_t *win)
{
    return win == resizing && resize_preview_active && wm_tiled_client(win);
}

void wm_flush_drag(void)
{
    if (!pending_drag)
        return;
    pending_drag = false;
    rect_t space = wm_workspace();
    if (resizing) {
        rect_t old = resizing->frame;
        int dx = drag_x - resize_start_x;
        int dy = drag_y - resize_start_y;
        int x0 = resize_start_frame.x;
        int y0 = resize_start_frame.y;
        int x1 = x0 + resize_start_frame.w;
        int y1 = y0 + resize_start_frame.h;
        if (resize_edges & 1u)
            x0 = CLAMP(x0 + dx, 0, x1 - WINDOW_MIN_W);
        if (resize_edges & 2u)
            x1 = CLAMP(x1 + dx, x0 + WINDOW_MIN_W, space.w);
        if (resize_edges & 4u)
            y0 = CLAMP(y0 + dy, 0, y1 - WINDOW_MIN_H);
        if (resize_edges & 8u)
            y1 = CLAMP(y1 + dy, y0 + WINDOW_MIN_H, space.h);
        rect_t next = rect_make(x0, y0, x1 - x0, y1 - y0);
        if (next.x == old.x && next.y == old.y && next.w == old.w && next.h == old.h)
            return;
        resizing->frame = next;
        rect_t strips[4];
        unsigned n = rect_subtract(old, resizing->frame, strips);
        for (unsigned i = 0; i < n; i++)
            wm_expose(strips[i]);
        /* The rounded top corners may now reveal the window below. */
        if (next.x != old.x || next.y != old.y || next.w != old.w) {
            wm_expose(rect_make(next.x, next.y, 2, 2));
            wm_expose(rect_make(next.x + next.w - 2, next.y, 2, 2));
        }
        wm_invalidate(resizing);
        if (!wm_resize_preview(resizing) && resizing->cls->on_resize)
            resizing->cls->on_resize(resizing, wm_client_rect(resizing));
        return;
    }
    rect_t old = dragging->frame;
    int nx = CLAMP(drag_x - drag_offset_x, -old.w + 80, space.w - 80);
    int ny = CLAMP(drag_y - drag_offset_y, 0, space.h - TITLEBAR_HEIGHT);
    int zone = dragging->type == CIEL_WIN_NORMAL
                   ? (drag_x <= 4 ? -1 : drag_x >= space.w - 5 ? 1 : drag_y <= 2 ? 2 : 0)
                   : 0;
    set_snap_zone(zone);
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
            window_t *dragged = dragging;
            int zone = snap_zone;
            set_snap_zone(0);
            if (finish && resize_preview_active)
                gfx_end_preview();
            dragging = resizing = NULL;
            resize_edges = 0;
            resize_preview_active = false;
            if (finish && wm_tiled_client(finish) && finish->cls->on_resize &&
                (finish->frame.w != resize_start_frame.w ||
                 finish->frame.h != resize_start_frame.h)) {
                finish->cls->on_resize(finish, wm_client_rect(finish));
                wm_invalidate(finish);
            }
            if (dragged && zone) {
                if (zone == 2)
                    wm_maximize(dragged);
                else
                    wm_snap(dragged, zone);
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

    if ((ev->pressed & MOUSE_RIGHT) && rect_contains(wm_titlebar_rect(win), ev->x, ev->y)) {
        if (win != wm_focused())
            wm_focus(win);
        shell_open_window_menu(ev->x, ev->y, win);
        return true;
    }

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
        unsigned edges = wm_resize_edges_at(win, ev->x, ev->y);
        if (edges) {
            rect_t workspace = wm_workspace();
            resize_preview_active = !(edges & (1u | 4u)) &&
                wm_tiled_client(win) && wm_clean_top(win) && shell_workspace_clear() &&
                client.y + client.h <= workspace.y + workspace.h;
            if (resize_preview_active)
                gfx_begin_preview(client);
            resizing           = win;
            resize_edges       = edges;
            resize_start_frame = win->frame;
            resize_start_x     = ev->x;
            resize_start_y     = ev->y;
            return true;
        }
        if (rect_contains(wm_titlebar_rect(win), ev->x, ev->y)) {
            uint64_t now = timer_ticks();
            if (win->type == CIEL_WIN_NORMAL && last_title_window == win &&
                now - last_title_click < DOUBLE_CLICK_MS) {
                last_title_window = NULL;
                wm_toggle_maximize(win);
                return true;
            }
            last_title_window = win;
            last_title_click  = now;
            if (win->maximized && win->type == CIEL_WIN_NORMAL) {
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
    if (resizing == win && resize_preview_active)
        gfx_end_preview();
    if (dragging == win)
        set_snap_zone(0);
    if (dragging == win || resizing == win) {
        dragging = resizing = NULL;
        resize_edges = 0;
        resize_preview_active = false;
        pending_drag = false;
    }
    if (last_title_window == win)
        last_title_window = NULL;
}
