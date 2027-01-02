#include "internal.h"

/* Geometry */

rect_t wm_client_rect(const window_t *win)
{
    if (win->type == CIEL_WIN_POPUP)
        return win->frame;
    return rect_make(win->frame.x + WINDOW_BORDER,
                     win->frame.y + TITLEBAR_HEIGHT,
                     win->frame.w - 2 * WINDOW_BORDER,
                     win->frame.h - TITLEBAR_HEIGHT - WINDOW_BORDER);
}

rect_t wm_close_button_rect(const window_t *win)
{
    if (win->type == CIEL_WIN_POPUP)
        return rect_make(0, 0, 0, 0);
    return rect_make(win->frame.x + win->frame.w - BUTTON_SIZE - BUTTON_GAP,
                     win->frame.y + (TITLEBAR_HEIGHT - BUTTON_SIZE) / 2,
                     BUTTON_SIZE, BUTTON_SIZE);
}

rect_t wm_maximize_button_rect(const window_t *win)
{
    if (win->type != CIEL_WIN_NORMAL)
        return rect_make(0, 0, 0, 0);
    rect_t close = wm_close_button_rect(win);
    return rect_make(close.x - BUTTON_SIZE - BUTTON_GAP, close.y,
                     BUTTON_SIZE, BUTTON_SIZE);
}

rect_t wm_minimize_button_rect(const window_t *win)
{
    if (win->type != CIEL_WIN_NORMAL)
        return rect_make(0, 0, 0, 0);
    rect_t maximize = wm_maximize_button_rect(win);
    return rect_make(maximize.x - BUTTON_SIZE - BUTTON_GAP, maximize.y,
                     BUTTON_SIZE, BUTTON_SIZE);
}

rect_t wm_resize_grip_rect(const window_t *win)
{
    if (win->type != CIEL_WIN_NORMAL)
        return rect_make(0, 0, 0, 0);
    return rect_make(win->frame.x + win->frame.w - RESIZE_GRIP,
                     win->frame.y + win->frame.h - RESIZE_GRIP, RESIZE_GRIP,
                     RESIZE_GRIP);
}

rect_t wm_titlebar_rect(const window_t *win)
{
    if (win->type == CIEL_WIN_POPUP)
        return rect_make(0, 0, 0, 0);
    return rect_make(win->frame.x, win->frame.y, win->frame.w,
                     TITLEBAR_HEIGHT);
}

unsigned wm_resize_edges_at(const window_t *win, int x, int y)
{
    if (!win || win->type != CIEL_WIN_NORMAL || win->maximized ||
        !rect_contains(win->frame, x, y))
        return 0;
    if (rect_contains(wm_close_button_rect(win), x, y) ||
        rect_contains(wm_maximize_button_rect(win), x, y) ||
        rect_contains(wm_minimize_button_rect(win), x, y))
        return 0;
    if (rect_contains(wm_resize_grip_rect(win), x, y))
        return 2u | 8u; /* right | bottom */

    enum { MARGIN = 5, CORNER = 12 };
    int lx = x - win->frame.x;
    int ly = y - win->frame.y;
    int rx = win->frame.x + win->frame.w - 1 - x;
    int by = win->frame.y + win->frame.h - 1 - y;

    unsigned edges = 0;
    if (lx < MARGIN)
        edges |= 1u;
    else if (rx < MARGIN)
        edges |= 2u;
    if (ly < MARGIN)
        edges |= 4u;
    else if (by < MARGIN)
        edges |= 8u;

    /* Slightly wider corner grab when already on an edge */
    if (edges & (1u | 2u)) {
        if (ly < CORNER)
            edges |= 4u;
        else if (by < CORNER)
            edges |= 8u;
    } else if (edges & (4u | 8u)) {
        if (lx < CORNER)
            edges |= 1u;
        else if (rx < CORNER)
            edges |= 2u;
    }
    return edges;
}
