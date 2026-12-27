#include "internal.h"
#include <ciel/lib/string.h>

/* Drawing */

bool wm_is_top_corner_cut(int sx, int sy, int w)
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
    if (!win || win->minimized || win->awaiting_frame)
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
    rect_t visible_damage = rect_intersect(win->frame, damage);
    bool whole = visible_damage.w == fw && visible_damage.h == fh;
    bool cache = whole && wm_surface_resize(win);
    gfx_clip_reset();
    gfx_clip_push(visible_damage);
    if (whole)
        gfx_mark_dirty(fx, fy, fw, fh);
    rect_t client = wm_client_rect(win);
    rect_t content = rect_intersect(client, visible_damage);
    if (content.w == visible_damage.w && content.h == visible_damage.h)
        goto draw_content;

    /* Retained clients cover their entire content, including empty tiles. */
    if (!win->retained)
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
    rect_t  close = wm_close_button_rect(win);
    rect_t  mini  = wm_minimize_button_rect(win);
    rect_t  maxi  = wm_maximize_button_rect(win);
    color_t glyph = focused ? RGB(0xff, 0xff, 0xff) : RGB(0xe2, 0xe9, 0xf4);
    draw_maximize_glyph(maxi, glyph);
    draw_button_glyph(close, true, glyph);
    draw_button_glyph(mini, false, glyph);

    /* Client area */
draw_content:
    gfx_clip_push(client);
    if (!rect_empty(content) && win->cls->on_draw)
        win->cls->on_draw(win, client);
    gfx_clip_pop();

    /* Resize grip: 3x3 diagonal dot triangle in bottom-right corner */
    rect_t  grip = wm_resize_grip_rect(win);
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
    if (whole)
        win->needs_redraw = false;
}
