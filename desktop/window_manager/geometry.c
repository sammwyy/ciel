#include "internal.h"

/* Geometry */

rect_t wm_client_rect(const window_t *win)
{
    return rect_make(win->frame.x + WINDOW_BORDER,
                     win->frame.y + TITLEBAR_HEIGHT,
                     win->frame.w - 2 * WINDOW_BORDER,
                     win->frame.h - TITLEBAR_HEIGHT - WINDOW_BORDER);
}

rect_t wm_close_button_rect(const window_t *win)
{
    return rect_make(win->frame.x + win->frame.w - BUTTON_SIZE - BUTTON_GAP,
                     win->frame.y + (TITLEBAR_HEIGHT - BUTTON_SIZE) / 2,
                     BUTTON_SIZE, BUTTON_SIZE);
}

rect_t wm_maximize_button_rect(const window_t *win)
{
    rect_t close = wm_close_button_rect(win);
    return rect_make(close.x - BUTTON_SIZE - BUTTON_GAP, close.y,
                     BUTTON_SIZE, BUTTON_SIZE);
}

rect_t wm_minimize_button_rect(const window_t *win)
{
    rect_t maximize = wm_maximize_button_rect(win);
    return rect_make(maximize.x - BUTTON_SIZE - BUTTON_GAP, maximize.y,
                     BUTTON_SIZE, BUTTON_SIZE);
}

rect_t wm_resize_grip_rect(const window_t *win)
{
    return rect_make(win->frame.x + win->frame.w - RESIZE_GRIP,
                     win->frame.y + win->frame.h - RESIZE_GRIP, RESIZE_GRIP,
                     RESIZE_GRIP);
}

rect_t wm_titlebar_rect(const window_t *win)
{
    return rect_make(win->frame.x, win->frame.y, win->frame.w,
                     TITLEBAR_HEIGHT);
}
