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

static void draw_button_glyph(rect_t r, bool close_button, color_t color, bool focused)
{
    int cx = r.x + r.w / 2;
    int cy = r.y + r.h / 2;

    if (close_button) {
        for (int dy = -4; dy <= 4; dy++) {
            for (int dx = -4; dx <= 4; dx++) {
                int d1 = dx - dy;
                int d2 = dx + dy;
                if (d1 < 0) d1 = -d1;
                if (d2 < 0) d2 = -d2;
                int d = d1 < d2 ? d1 : d2;
                uint8_t a = d == 0 ? 255 : d == 1 ? 115 : 0;
                if (!a)
                    continue;
                if (focused && d == 0)
                    gfx_blend_pixel(cx + dx, cy + dy + 1, desktop_colors->shadow, 95);
                gfx_blend_pixel(cx + dx, cy + dy, color, a);
            }
        }
    } else {
        if (focused)
            gfx_blend_rect(cx - 4, cy + 5, 9, 1, desktop_colors->shadow, 95);
        gfx_fill_rect(cx - 4, cy + 3, 9, 2, color);
    }
}

static void draw_maximize_glyph(rect_t r, color_t color, bool focused)
{
    int bx = r.x + r.w / 2 - 4;
    int by = r.y + r.h / 2 - 4;
    if (focused) {
        gfx_blend_rect(bx + 1, by + 9, 8, 1, desktop_colors->shadow, 90);
        gfx_blend_rect(bx + 9, by + 1, 1, 8, desktop_colors->shadow, 90);
    }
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
    const desktop_palette_t *t = desktop_colors;
    color_t border  = focused ? t->frame : COLOR_BORDER;
    color_t inner   = focused ? t->bevel : COLOR_WINDOW_BG;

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
    if (win->type == CIEL_WIN_POPUP ||
        (content.w == visible_damage.w && content.h == visible_damage.h))
        goto draw_content;

    /* Retained clients cover their entire content, including empty tiles. */
    if (!win->retained)
        gfx_fill_rect(fx, fy + TITLEBAR_HEIGHT, fw, fh - TITLEBAR_HEIGHT,
                      COLOR_WINDOW_BG);

    /* Glossy early-2000s titlebar with subtly rounded top corners */
    int gloss_h = 8;
    color_t title = focused ? t->title : t->inactive;
    gfx_gradient_v(fx, fy + 2, fw, gloss_h, focused ? t->gloss : COLOR_PANEL, title);
    gfx_gradient_v(fx, fy + 2 + gloss_h, fw, TITLEBAR_HEIGHT - 2 - gloss_h,
                   focused ? t->title_base : t->recess, title);
    gfx_hline(fx + 2, fy + 1, fw - 4, focused ? t->bevel : COLOR_PANEL_LIGHT);
    gfx_hline(fx + 2, fy, fw - 4, border);

    /* Rounded corner edge pixels with subtle inner AA softening */
    gfx_pixel(fx + 1, fy + 1, border);
    gfx_pixel(fx + fw - 2, fy + 1, border);
    gfx_blend_pixel(fx + 2, fy + 1, border, 85);
    gfx_blend_pixel(fx + fw - 3, fy + 1, border, 85);
    gfx_blend_pixel(fx + 1, fy + 2, border, 85);
    gfx_blend_pixel(fx + fw - 2, fy + 2, border, 85);

    /* Side and bottom borders with crisp 1px inner light bevel */
    gfx_vline(fx, fy + 2, fh - 2, border);
    gfx_vline(fx + fw - 1, fy + 2, fh - 2, border);
    gfx_hline(fx, fy + fh - 1, fw, border);
    gfx_vline(fx + 1, fy + TITLEBAR_HEIGHT, fh - TITLEBAR_HEIGHT - 1, inner);
    gfx_vline(fx + fw - 2, fy + TITLEBAR_HEIGHT, fh - TITLEBAR_HEIGHT - 1,
              inner);
    gfx_hline(fx + 1, fy + fh - 2, fw - 2, inner);
    gfx_hline(fx + 1, fy + TITLEBAR_HEIGHT - 1, fw - 2, border);

    /* Center the caption in the frame, independently of the controls. */
    int btn_count = win->type == CIEL_WIN_NORMAL ? 3 : 1;
    rect_t title_area = rect_make(fx + 26, fy, fw - 26 - btn_count * BUTTON_SIZE - 4,
                                  TITLEBAR_HEIGHT);
    if (win->icon_name)
        widget_icon_name(fx + 6, fy + (TITLEBAR_HEIGHT - 16) / 2, 16,
                         win->icon_name);
    gfx_clip_push(title_area);
    int title_x = fx + (fw - gfx_text_bold_width(win->title)) / 2;
    int title_y = fy + (TITLEBAR_HEIGHT - FONT_H) / 2;
    if (focused)
        gfx_text_bold_alpha(title_x + 1, title_y + 1, win->title, t->shadow, 175);
    color_t glyph = focused ? COLOR_ACCENT_TEXT : COLOR_TEXT_DARK;
    gfx_text_bold(title_x, title_y, win->title, glyph);
    gfx_clip_pop();

    /* Minimalist flat early-2000s caption buttons like ref.png */
    rect_t  close = wm_close_button_rect(win);
    draw_button_glyph(close, true, glyph, focused);
    if (win->type == CIEL_WIN_NORMAL) {
        rect_t mini = wm_minimize_button_rect(win);
        rect_t maxi = wm_maximize_button_rect(win);
        draw_maximize_glyph(maxi, glyph, focused);
        draw_button_glyph(mini, false, glyph, focused);
    }

    /* Client area */
draw_content:
    gfx_clip_push(client);
    if (!rect_empty(content) && win->cls->on_draw)
        win->cls->on_draw(win, client);
    gfx_clip_pop();

    /* Resize grip: 3x3 diagonal dot triangle in bottom-right corner */
    if (win->type == CIEL_WIN_NORMAL) {
        rect_t  grip = wm_resize_grip_rect(win);
        color_t dot  = focused ? COLOR_TEXT_DIM : COLOR_BORDER;
        for (int row = 0; row < 3; row++)
            for (int col = 0; col <= row; col++)
                gfx_fill_rect(grip.x + grip.w - 5 - col * 4,
                              grip.y + grip.h - 5 - (2 - row) * 4, 2, 2, dot);
    }

    gfx_clip_pop();
    gfx_clip_reset();

    if (cache) {
        const fb_info_t *fb = gfx_info();
        rect_t visible = rect_intersect(
            win->frame, rect_make(0, 0, fb->width, fb->height));
        for (int y = visible.y; y < visible.y + visible.h; y++) {
            int sy = y - win->frame.y;
            int sx = visible.x - win->frame.x;
            uint32_t *dst = win->surface + (size_t)sy * win->frame.w + sx;
            if (fb->buf_bpp == 16) {
                const uint16_t *src16 = (const uint16_t *)fb->back + fb_row_index(fb, y) * fb->width + visible.x;
                for (int i = 0; i < visible.w; i++)
                    dst[i] = rgb565_to_888(src16[i]);
            } else {
                memcpy(dst, fb->back + fb_row_index(fb, y) * fb->width + visible.x,
                       (size_t)visible.w * sizeof(uint32_t));
            }
        }
        win->surface_valid = true;
    }
    if (whole)
        win->needs_redraw = false;
}
