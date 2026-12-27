/* Repaint damaged window surfaces in z-order and present the cursor last. */
#include <ciel/compositor.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/window_manager.h>

/* Mouse cursor */

#define CURSOR_W 12
#define CURSOR_H 19

/* '#' outline, '.' fill, ' ' transparent */
static const char *const cursor_shape[CURSOR_H] = {
    "#           ",
    "##          ",
    "#.#         ",
    "#..#        ",
    "#...#       ",
    "#....#      ",
    "#.....#     ",
    "#......#    ",
    "#.......#   ",
    "#........#  ",
    "#.....##### ",
    "#..#..#     ",
    "#.# #..#    ",
    "##  #..#    ",
    "#    #..#   ",
    "     #..#   ",
    "      #..#  ",
    "      #..#  ",
    "       ##   ",
};

static uint32_t cursor_backup[CURSOR_W * CURSOR_H];
static rect_t   cursor_rect;
static bool     cursor_drawn;

static void cursor_save_and_draw(int cx, int cy)
{
    const fb_info_t *fb = gfx_info();
    rect_t area = rect_intersect(rect_make(cx, cy, CURSOR_W, CURSOR_H),
                                 rect_make(0, 0, fb->width, fb->height));
    cursor_rect = area;
    if (rect_empty(area)) {
        cursor_drawn = false;
        return;
    }

    for (int y = 0; y < area.h; y++)
        for (int x = 0; x < area.w; x++)
            cursor_backup[y * CURSOR_W + x] =
                fb->back[(size_t)(area.y + y) * fb->width + area.x + x];

    for (int y = 0; y < area.h; y++) {
        const char *row = cursor_shape[area.y + y - cy];
        for (int x = 0; x < area.w; x++) {
            char c = row[area.x + x - cx];
            if (c == ' ')
                continue;
            fb->back[(size_t)(area.y + y) * fb->width + area.x + x] =
                (c == '#') ? RGB(0x10, 0x12, 0x18) : RGB(0xff, 0xff, 0xff);
        }
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
    cursor_drawn = true;
}

static void cursor_restore(void)
{
    if (!cursor_drawn)
        return;
    const fb_info_t *fb = gfx_info();
    for (int y = 0; y < cursor_rect.h; y++)
        for (int x = 0; x < cursor_rect.w; x++)
            fb->back[(size_t)(cursor_rect.y + y) * fb->width + cursor_rect.x +
                     x] = cursor_backup[y * CURSOR_W + x];
    cursor_drawn = false;
}

static rect_t extend_damage(rect_t a, rect_t b)
{
    if (rect_empty(a))
        return b;
    int x0 = MIN(a.x, b.x), y0 = MIN(a.y, b.y);
    int x1 = MAX(a.x + a.w, b.x + b.w);
    int y1 = MAX(a.y + a.h, b.y + b.h);
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

static void composite(bool full)
{
    if (full) {
        gfx_clip_reset();
        shell_draw_wallpaper();
        for (window_t *w = wm_bottom(); w; w = w->above)
            wm_draw_window(w, w->frame);
        shell_draw_overlays(true);
        return;
    }

    /* Render invalidated windows independently, then compose every cached
     * surface bottom-to-top.  A lower window can never paint over a higher
     * one just because it happened to be invalidated later. */
    rect_t exposed[16];
    size_t nexposed = wm_take_exposed(exposed, ARRAY_SIZE(exposed));
    rect_t repaint = rect_make(0, 0, 0, 0);
    for (size_t i = 0; i < nexposed; i++) {
        repaint = extend_damage(repaint, exposed[i]);
        shell_damage_overlays(exposed[i]);
    }
    for (window_t *w = wm_bottom(); w; w = w->above)
        if (!w->minimized && w->needs_redraw)
            repaint = extend_damage(repaint, w->frame);

    if (!rect_empty(repaint)) {
        gfx_clip_push(repaint);
        shell_draw_wallpaper();
        gfx_clip_pop();
        for (window_t *w = wm_bottom(); w; w = w->above) {
            if (w->minimized || rect_empty(rect_intersect(w->frame, repaint)))
                continue;
            if (w->needs_redraw || !wm_window_cached(w))
                wm_draw_window(w, repaint);
            gfx_clip_push(repaint);
            wm_blit_window(w);
            gfx_clip_pop();
            shell_damage_overlays(w->frame);
        }
    }
    shell_draw_overlays(false);
}

void compositor_present(bool repaint, bool full)
{
    /* Repair the area covered by the cursor in the previous frame. */
    if (!rect_empty(cursor_rect))
        gfx_mark_dirty(cursor_rect.x, cursor_rect.y, cursor_rect.w, cursor_rect.h);
    if (repaint || full)
        composite(full);

    int mx, my;
    mouse_get_position(&mx, &my);
    cursor_save_and_draw(mx, my);
    gfx_present();
    cursor_restore();
}
