/* Repaint damaged window surfaces in z-order and present the cursor last. */
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/window_manager.h>

ciel_frame_stats_t frame_stats;

/* Mouse cursor */

#define CURSOR_W 12
#define CURSOR_H 19
#define ALT_CUR_S 15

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

static const char *const cursor_ew[ALT_CUR_S] = {
    "               ",
    "               ",
    "               ",
    "   #       #   ",
    "  ##       ##  ",
    " #.#       #.# ",
    "#..#########..#",
    "#.............#",
    "#..#########..#",
    " #.#       #.# ",
    "  ##       ##  ",
    "   #       #   ",
    "               ",
    "               ",
    "               ",
};

static const char *const cursor_ns[ALT_CUR_S] = {
    "      ###      ",
    "     #...#     ",
    "    #.....#    ",
    "   #.......#   ",
    "   ###...###   ",
    "     #...#     ",
    "     #...#     ",
    "     #...#     ",
    "     #...#     ",
    "     #...#     ",
    "   ###...###   ",
    "   #.......#   ",
    "    #.....#    ",
    "     #...#     ",
    "      ###      ",
};

static const char *const cursor_nwse[ALT_CUR_S] = {
    "               ",
    " ######        ",
    " #....#        ",
    " #...#         ",
    " #....#        ",
    " #.#...#       ",
    " ## #...#      ",
    "     #...#     ",
    "      #...# ## ",
    "       #...#.# ",
    "        #....# ",
    "         #...# ",
    "        #....# ",
    "        ###### ",
    "               ",
};

static const char *const cursor_nesw[ALT_CUR_S] = {
    "               ",
    "        ###### ",
    "        #....# ",
    "         #...# ",
    "        #....# ",
    "       #...#.# ",
    "      #...# ## ",
    "     #...#     ",
    " ## #...#      ",
    " #.#...#       ",
    " #....#        ",
    " #...#         ",
    " #....#        ",
    " ######        ",
    "               ",
};

static const char *const cursor_move[ALT_CUR_S] = {
    "       #       ",
    "      #.#      ",
    "     #...#     ",
    "    ###.###    ",
    "   #  #.#  #   ",
    "  ##  #.#  ##  ",
    " #.#  #.#  #.# ",
    "#...###.###...#",
    " #.#  #.#  #.# ",
    "  ##  #.#  ##  ",
    "   #  #.#  #   ",
    "    ###.###    ",
    "     #...#     ",
    "      #.#      ",
    "       #       ",
};

enum { CURSOR_SH_W = CURSOR_W + 3, CURSOR_SH_H = CURSOR_H + 3, CURSOR_SPAN = CURSOR_W + 14 };
static uint32_t cursor_backup[CURSOR_SPAN * CURSOR_SH_H];
static rect_t   cursor_rect;
static bool     cursor_drawn;
static wm_cursor_t active_cursor;

static const char *const *shape_rows(wm_cursor_t kind, int *w, int *h, int *hx, int *hy)
{
    *hx = *hy = ALT_CUR_S / 2;
    *w = *h = ALT_CUR_S;
    switch (kind) {
    case WM_CURSOR_EW:   return cursor_ew;
    case WM_CURSOR_NS:   return cursor_ns;
    case WM_CURSOR_NWSE: return cursor_nwse;
    case WM_CURSOR_NESW: return cursor_nesw;
    case WM_CURSOR_MOVE: return cursor_move;
    default:
        *w = CURSOR_W;
        *h = CURSOR_H;
        *hx = *hy = 0;
        return cursor_shape;
    }
}

static bool shape_solid(const char *const *rows, int w, int h, int x, int y)
{
    return x >= 0 && x < w && y >= 0 && y < h && rows[y][x] != ' ';
}

static uint32_t shape_pixel(wm_cursor_t kind, unsigned x, unsigned y)
{
    int w, h, hx, hy;
    const char *const *rows = shape_rows(kind, &w, &h, &hx, &hy);
    if ((int)x < w && (int)y < h) {
        char c = rows[y][x];
        if (c == '#')
            return 0xff101212;
        if (c == '.')
            return 0xffffffff;
    }
    int sx = (int)x - 2, sy = (int)y - 2;
    unsigned cov = 0;
    if (shape_solid(rows, w, h, sx, sy))
        cov += 4;
    if (shape_solid(rows, w, h, sx - 1, sy))
        cov += 1;
    if (shape_solid(rows, w, h, sx + 1, sy))
        cov += 1;
    if (shape_solid(rows, w, h, sx, sy - 1))
        cov += 1;
    if (shape_solid(rows, w, h, sx, sy + 1))
        cov += 1;
    if (!cov)
        return 0;
    uint32_t alpha = cov * 10u;
    return (alpha << 24) | 0x060910u;
}

static uint32_t cursor_pixel(unsigned x, unsigned y)
{
    return shape_pixel(WM_CURSOR_ARROW, x, y);
}

rect_t compositor_move_window(rect_t src, int dx, int dy)
{
    if (!gfx_can_accel() || !shell_workspace_clear())
        return (rect_t){0};
    /* Only the first two title rows contain transparent corner pixels.
     * The remaining chrome can travel with the clean client in one blit. */
    src.y += 2;
    src.h -= 2;
    /* The old cursor is in VRAM but not in the restored back buffer. */
    if (!rect_empty(rect_intersect(src, cursor_rect))) {
        int skip = cursor_rect.y + cursor_rect.h - src.y;
        src.y += skip;
        src.h -= skip;
    }
    rect_t space = wm_workspace();
    src = rect_intersect(src, space);
    space.x -= dx;
    space.y -= dy;
    src = rect_intersect(src, space);
    if (src.w * src.h < 16384 || !gfx_move_rect(src, src.x + dx, src.y + dy))
        return (rect_t){0};
    return rect_make(src.x + dx, src.y + dy, src.w, src.h);
}

static void cursor_save_and_draw(int cx, int cy)
{
    wm_cursor_t kind = wm_cursor_at(cx, cy);
    bool copy = kind == WM_CURSOR_ARROW && wm_drag_over_target(cx, cy);
    bool hardware = false;
    if (kind == WM_CURSOR_ARROW) {
        hardware = gfx_cursor(cx, cy, cursor_pixel, CURSOR_SH_W, CURSOR_SH_H);
        if (hardware && !copy) {
            active_cursor = kind;
            cursor_rect = (rect_t){0};
            return;
        }
    } else if (active_cursor == WM_CURSOR_ARROW) {
        gfx_hide_cursor();
    }
    active_cursor = kind;

    int sw, sh, hx, hy;
    shape_rows(kind, &sw, &sh, &hx, &hy);
    int draw_x = cx - hx;
    int draw_y = cy - hy;
    int draw_w = copy ? CURSOR_SPAN : sw + 3;
    int draw_h = sh + 3;

    const fb_info_t *fb = gfx_info();
    rect_t area = rect_intersect(rect_make(draw_x, draw_y, draw_w, draw_h),
                                 rect_make(0, 0, fb->width, fb->height));
    cursor_rect = area;
    if (rect_empty(area)) {
        cursor_drawn = false;
        return;
    }

    for (int y = 0; y < area.h; y++)
        for (int x = 0; x < area.w; x++)
            cursor_backup[y * CURSOR_SPAN + x] = fb_read_px(fb, area.x + x, area.y + y);

    for (int y = 0; y < area.h; y++) {
        for (int x = 0; x < area.w; x++) {
            int px = area.x + x - draw_x, py = area.y + y - draw_y;
            uint32_t color = !hardware && px >= 0 && px < sw + 3 && py >= 0 && py < sh + 3 ?
                             shape_pixel(kind, (unsigned)px, (unsigned)py) : 0;
            /* Keep the copy badge independent of cached hardware sprites. */
            if (copy && px >= 13 && py >= 6 && py <= 18) {
                bool edge = px == 13 || px == 25 || py == 6 || py == 18;
                bool plus = (px == 19 && py >= 8 && py <= 16) || (py == 12 && px >= 15 && px <= 23);
                color = edge || plus ? 0xff101212 : 0xffffffff;
            }
            unsigned alpha = color >> 24;
            if (!alpha)
                continue;
            if (alpha == 255) {
                fb_write_px(fb, area.x + x, area.y + y, color & 0xffffffu);
            } else {
                uint32_t d = fb_read_px(fb, area.x + x, area.y + y);
                unsigned t = alpha + (alpha >> 7);
                unsigned rb = ((d & 0xff00ffu) * (256u - t) + (color & 0xff00ffu) * t + 0x800080u) >> 8;
                unsigned g = ((d & 0x00ff00u) * (256u - t) + (color & 0x00ff00u) * t + 0x008000u) >> 8;
                fb_write_px(fb, area.x + x, area.y + y, (rb & 0xff00ffu) | (g & 0x00ff00u));
            }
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
            fb_write_px(fb, cursor_rect.x + x, cursor_rect.y + y,
                        cursor_backup[y * CURSOR_SPAN + x]);
    cursor_drawn = false;
}

static void cursor_draw_band(int cx, int cy, wm_cursor_t kind, bool copy,
                             bool hardware, rect_t band)
{
    int sw, sh, hx, hy;
    shape_rows(kind, &sw, &sh, &hx, &hy);
    int draw_x = cx - hx;
    int draw_y = cy - hy;
    int draw_w = copy ? CURSOR_SPAN : sw + 3;
    int draw_h = sh + 3;
    const fb_info_t *fb = gfx_info();
    rect_t area = rect_intersect(rect_make(draw_x, draw_y, draw_w, draw_h), band);
    if (rect_empty(area))
        return;
    for (int y = 0; y < area.h; y++) {
        for (int x = 0; x < area.w; x++) {
            int px = area.x + x - draw_x, py = area.y + y - draw_y;
            uint32_t color = !hardware && px >= 0 && px < sw + 3 && py >= 0 && py < sh + 3 ?
                             shape_pixel(kind, (unsigned)px, (unsigned)py) : 0;
            if (copy && px >= 13 && py >= 6 && py <= 18) {
                bool edge = px == 13 || px == 25 || py == 6 || py == 18;
                bool plus = (px == 19 && py >= 8 && py <= 16) || (py == 12 && px >= 15 && px <= 23);
                color = edge || plus ? 0xff101212 : 0xffffffff;
            }
            unsigned alpha = color >> 24;
            if (!alpha)
                continue;
            if (alpha == 255) {
                fb_write_px(fb, area.x + x, area.y + y, color & 0xffffffu);
            } else {
                uint32_t d = fb_read_px(fb, area.x + x, area.y + y);
                unsigned t = alpha + (alpha >> 7);
                unsigned rb = ((d & 0xff00ffu) * (256u - t) + (color & 0xff00ffu) * t + 0x800080u) >> 8;
                unsigned g = ((d & 0x00ff00u) * (256u - t) + (color & 0x00ff00u) * t + 0x008000u) >> 8;
                fb_write_px(fb, area.x + x, area.y + y, (rb & 0xff00ffu) | (g & 0x00ff00u));
            }
        }
    }
}

#define OCC_MAX_RECTS 32
#define OCC_MAX_WINS  32
#define OCC_MAX_POOL  64

static inline rect_t window_opaque_rect(const window_t *w)
{
    if (w->type == CIEL_WIN_POPUP)
        return w->frame;
    if (w->frame.h <= 2)
        return rect_make(0, 0, 0, 0);
    return rect_make(w->frame.x, w->frame.y + 2, w->frame.w, w->frame.h - 2);
}

static void region_subtract(rect_t *list, unsigned *count, unsigned max, rect_t cut)
{
    if (rect_empty(cut) || *count == 0)
        return;
    rect_t next[OCC_MAX_RECTS];
    unsigned nnext = 0;
    for (unsigned i = 0; i < *count; i++) {
        rect_t strips[4];
        unsigned ns = rect_subtract(list[i], cut, strips);
        if (nnext + ns + (*count - 1 - i) <= max) {
            for (unsigned k = 0; k < ns; k++)
                next[nnext++] = strips[k];
        } else if (nnext < max) {
            next[nnext++] = list[i];
        }
    }
    for (unsigned i = 0; i < nnext; i++)
        list[i] = next[i];
    *count = nnext;
}

static void draw_window_rect(window_t *w, rect_t area, bool force_redraw)
{
    if (force_redraw || w->needs_redraw || !wm_window_cached(w))
        wm_draw_window(w, area);
    else {
        gfx_clip_push(area);
        wm_blit_window(w);
        gfx_clip_pop();
    }
}

/* Clip wallpaper and lower windows against opaque higher windows so covered
 * areas are never overdrawn. Top-down collects visible sub-rectangles while
 * subtracting opaque bodies (below the 2px rounded corner rows); bottom-up
 * paints each layer strictly inside its visible rectangles. */
static void repair_layers(rect_t damage, window_t *first, bool force_redraw)
{
    if (rect_empty(damage))
        return;

    rect_t rem[OCC_MAX_RECTS];
    rem[0] = damage;
    unsigned nrem = 1;

    window_t *wins[OCC_MAX_WINS];
    uint16_t  win_off[OCC_MAX_WINS];
    uint16_t  win_cnt[OCC_MAX_WINS];
    rect_t    vis_pool[OCC_MAX_POOL];
    unsigned  nwins = 0;
    unsigned  npool = 0;
    bool      overflow = false;

    for (window_t *w = wm_top(); w && nrem > 0; w = w->below) {
        if (w->minimized || w->awaiting_frame || !wm_on_workspace(w)) {
            if (w == first)
                break;
            continue;
        }
        rect_t hit = rect_intersect(w->frame, damage);
        if (rect_empty(hit)) {
            if (w == first)
                break;
            continue;
        }

        /* When repairing a single window onto an existing backbuffer, opaque
         * windows above it are already valid; only their 2px non-opaque top
         * corner strip needs repainting if touched. */
        rect_t paint_bounds = w->frame;
        bool need_paint = true;
        if (first && w != first) {
            if (w->type == CIEL_WIN_POPUP)
                need_paint = false;
            else
                paint_bounds = rect_make(w->frame.x, w->frame.y,
                                         w->frame.w, MIN(2, w->frame.h));
        }

        if (need_paint) {
            unsigned start = npool;
            for (unsigned i = 0; i < nrem; i++) {
                rect_t vis = rect_intersect(rem[i], paint_bounds);
                if (rect_empty(vis))
                    continue;
                if (npool < OCC_MAX_POOL) {
                    vis_pool[npool++] = vis;
                } else {
                    overflow = true;
                    break;
                }
            }
            if (overflow)
                break;
            if (npool > start) {
                if (nwins < OCC_MAX_WINS) {
                    wins[nwins]    = w;
                    win_off[nwins] = (uint16_t)start;
                    win_cnt[nwins] = (uint16_t)(npool - start);
                    nwins++;
                } else {
                    overflow = true;
                    break;
                }
            }
        }

        region_subtract(rem, &nrem, OCC_MAX_RECTS, window_opaque_rect(w));
        if (w == first)
            break;
    }

    if (overflow) {
        if (!first) {
            gfx_clip_push(damage);
            shell_draw_wallpaper();
            gfx_clip_pop();
            first = wm_bottom();
        }
        for (window_t *w = first; w; w = w->above) {
            if (w->minimized || w->awaiting_frame || !wm_on_workspace(w) ||
                rect_empty(rect_intersect(w->frame, damage)))
                continue;
            draw_window_rect(w, damage, force_redraw);
        }
        return;
    }

    if (!first && nrem > 0) {
        for (unsigned i = 0; i < nrem; i++) {
            gfx_clip_push(rem[i]);
            shell_draw_wallpaper();
            gfx_clip_pop();
        }
    }

    for (unsigned k = nwins; k > 0; k--) {
        window_t *w = wins[k - 1];
        unsigned off = win_off[k - 1];
        unsigned cnt = win_cnt[k - 1];
        for (unsigned j = 0; j < cnt; j++)
            draw_window_rect(w, vis_pool[off + j], force_redraw);
    }
}

static void repair(rect_t damage, window_t *first)
{
    repair_layers(damage, first, false);
    shell_damage_overlays(damage);
}

static void composite(bool full)
{
    rect_t exposed[16];
    size_t nexposed = wm_take_exposed(exposed, ARRAY_SIZE(exposed));
    if (full) {
        const fb_info_t *fb = gfx_info();
        gfx_clip_reset();
        repair_layers(rect_make(0, 0, fb->width, fb->height), NULL, true);
        for (window_t *w = wm_bottom(); w; w = w->above)
            if (wm_on_workspace(w) && w->needs_redraw)
                w->surface_valid = w->needs_redraw = false;
        shell_draw_overlays(true);
        return;
    }

    for (window_t *w = wm_bottom(); w; w = w->above) {
        if (w->minimized || w->awaiting_frame || !wm_on_workspace(w) || !w->needs_redraw)
            continue;
        rect_t strips[4];
        unsigned n = rect_subtract(w->frame, w->preserved, strips);
        for (unsigned i = 0; i < n; i++)
            repair(strips[i], w);
        /* A fully occluded cached window must rebuild on next exposure. */
        if (w->needs_redraw)
            w->surface_valid = w->needs_redraw = false;
    }
    for (size_t i = 0; i < nexposed; i++)
        repair(exposed[i], NULL);
    shell_draw_overlays(false);
}

static void add_dirty_rect(rect_t *list, unsigned *count, unsigned max, rect_t r, rect_t screen)
{
    r = rect_intersect(r, screen);
    if (rect_empty(r))
        return;
    for (unsigned i = 0; i < *count; i++) {
        rect_t a = list[i];
        if (r.x >= a.x && r.y >= a.y && r.x + r.w <= a.x + a.w && r.y + r.h <= a.y + a.h)
            return;
        if (r.x <= a.x + a.w && a.x <= r.x + r.w && r.y <= a.y + a.h && a.y <= r.y + r.h) {
            int x0 = MIN(a.x, r.x), y0 = MIN(a.y, r.y);
            int x1 = MAX(a.x + a.w, r.x + r.w), y1 = MAX(a.y + a.h, r.y + r.h);
            list[i] = rect_make(x0, y0, x1 - x0, y1 - y0);
            return;
        }
    }
    if (*count < max) {
        list[(*count)++] = r;
    } else {
        list[0] = screen;
        *count = 1;
    }
}

static bool prepare_band_cursor(int *mx_out, int *my_out, wm_cursor_t *kind_out,
                                bool *copy_out, bool *hw_out, rect_t *cur_out)
{
    const fb_info_t *fb = gfx_info();
    int mx, my;
    mouse_get_position(&mx, &my);
    wm_cursor_t kind = wm_cursor_at(mx, my);
    bool copy = kind == WM_CURSOR_ARROW && wm_drag_over_target(mx, my);
    bool hardware = false;
    if (kind == WM_CURSOR_ARROW)
        hardware = gfx_cursor(mx, my, cursor_pixel, CURSOR_SH_W, CURSOR_SH_H);
    else if (active_cursor == WM_CURSOR_ARROW)
        gfx_hide_cursor();
    active_cursor = kind;
    rect_t cur = {0};
    if (!hardware || copy) {
        int sw, sh, hx, hy;
        shape_rows(kind, &sw, &sh, &hx, &hy);
        cur = rect_intersect(rect_make(mx - hx, my - hy, copy ? CURSOR_SPAN : sw + 3, sh + 3),
                             rect_make(0, 0, fb->width, fb->height));
    }
    *mx_out = mx;
    *my_out = my;
    *kind_out = kind;
    *copy_out = copy;
    *hw_out = hardware;
    *cur_out = cur;
    return !rect_empty(cur);
}

void compositor_render_band(rect_t band)
{
    gfx_band_begin(band.y, band);
    repair(band, NULL);
    gfx_clip_reset();
    shell_draw_overlays_band(band);
}

void compositor_present_custom(void (*paint)(void *ctx, rect_t band), void *ctx, rect_t area)
{
    const fb_info_t *fb = gfx_info();
    if (!fb || !fb->active || !paint)
        return;
    if (fb->band_h <= 0) {
        if (!rect_empty(area)) {
            gfx_clip_reset();
            gfx_clip_push(area);
            paint(ctx, area);
            gfx_clip_pop();
        }
        compositor_present(false, false);
        return;
    }
    rect_t screen = rect_make(0, 0, fb->width, fb->height);
    int mx, my;
    wm_cursor_t kind;
    bool copy, hardware;
    rect_t new_cur;
    prepare_band_cursor(&mx, &my, &kind, &copy, &hardware, &new_cur);
    rect_t dirty[8];
    unsigned ndirty = 0;
    add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), area, screen);
    if (!rect_empty(cursor_rect))
        add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), cursor_rect, screen);
    if (!rect_empty(new_cur))
        add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), new_cur, screen);
    for (unsigned i = 0; i < ndirty; i++) {
        rect_t r = dirty[i];
        for (int by = r.y; by < r.y + r.h; by += fb->band_h) {
            int bh = MIN(fb->band_h, r.y + r.h - by);
            rect_t band = rect_make(r.x, by, r.w, bh);
            gfx_band_begin(by, band);
            paint(ctx, band);
            if (!rect_empty(new_cur) && !rect_empty(rect_intersect(new_cur, band)))
                cursor_draw_band(mx, my, kind, copy, hardware, band);
            frame_stats.pixels += gfx_present_band(band);
        }
    }
    cursor_rect = new_cur;
    cursor_drawn = false;
    gfx_band_end();
}

static void compositor_present_band(bool repaint, bool full, uint32_t begin,
                                    uint32_t *compose_us, uint32_t *present_us)
{
    const fb_info_t *fb = gfx_info();
    rect_t screen = rect_make(0, 0, fb->width, fb->height);
    int mx, my;
    wm_cursor_t kind;
    bool copy, hardware;
    rect_t new_cur;
    prepare_band_cursor(&mx, &my, &kind, &copy, &hardware, &new_cur);

    rect_t exposed[16];
    size_t nexposed = wm_take_exposed(exposed, ARRAY_SIZE(exposed));
    rect_t ov_rects[8];
    unsigned nov = 0;
    bool force_full = full || (repaint && shell_collect_overlay_rects(ov_rects, &nov, ARRAY_SIZE(ov_rects)));

    rect_t dirty[24];
    unsigned ndirty = 0;
    if (force_full) {
        dirty[0] = screen;
        ndirty = 1;
        full = true;
    } else {
        if (!rect_empty(cursor_rect))
            add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), cursor_rect, screen);
        if (!rect_empty(new_cur))
            add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), new_cur, screen);
        if (repaint) {
            for (size_t i = 0; i < nexposed; i++)
                add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), exposed[i], screen);
            for (unsigned i = 0; i < nov; i++)
                add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), ov_rects[i], screen);
            for (window_t *w = wm_bottom(); w; w = w->above) {
                if (w->minimized || w->awaiting_frame || !wm_on_workspace(w) || !w->needs_redraw)
                    continue;
                rect_t strips[4];
                unsigned n = rect_subtract(w->frame, w->preserved, strips);
                for (unsigned i = 0; i < n; i++)
                    add_dirty_rect(dirty, &ndirty, ARRAY_SIZE(dirty), strips[i], screen);
            }
        }
    }

    uint32_t pres_total = 0;
    for (unsigned i = 0; i < ndirty; i++) {
        rect_t r = dirty[i];
        for (int by = r.y; by < r.y + r.h; by += fb->band_h) {
            int bh = MIN(fb->band_h, r.y + r.h - by);
            rect_t band = rect_make(r.x, by, r.w, bh);
            compositor_render_band(band);
            if (!rect_empty(new_cur) && !rect_empty(rect_intersect(new_cur, band)))
                cursor_draw_band(mx, my, kind, copy, hardware, band);
            uint32_t t0 = timer_monotonic_us();
            frame_stats.pixels += gfx_present_band(band);
            pres_total += timer_monotonic_us() - t0;
        }
    }
    gfx_band_end();
    if (repaint || full) {
        for (window_t *w = wm_bottom(); w; w = w->above)
            if (wm_on_workspace(w))
                w->needs_redraw = false;
        shell_clear_overlay_damage();
    }
    cursor_rect = new_cur;
    cursor_drawn = false;

    uint32_t end = timer_monotonic_us();
    uint32_t total = end - begin;
    uint32_t comp = total > pres_total ? total - pres_total : 0;
    frame_stats.frames++;
    frame_stats.full_frames += full;
    frame_stats.slow_frames += total > FRAME_MS * 1000;
    *compose_us += comp;
    *present_us += pres_total;
    frame_stats.compose_ms += *compose_us / 1000;
    frame_stats.present_ms += *present_us / 1000;
    *compose_us %= 1000;
    *present_us %= 1000;
}

void compositor_present(bool repaint, bool full)
{
    static uint32_t compose_us, present_us;
    uint32_t begin = timer_monotonic_us();
    const fb_info_t *fb = gfx_info();
    if (fb && fb->band_h > 0) {
        compositor_present_band(repaint, full, begin, &compose_us, &present_us);
        return;
    }
    /* Repair the area covered by the cursor in the previous frame. */
    if (!rect_empty(cursor_rect))
        gfx_mark_dirty(cursor_rect.x, cursor_rect.y, cursor_rect.w, cursor_rect.h);
    if (repaint || full)
        composite(full);

    int mx, my;
    mouse_get_position(&mx, &my);
    cursor_save_and_draw(mx, my);
    uint32_t composed = timer_monotonic_us();
    frame_stats.pixels += gfx_present();
    cursor_restore();
    uint32_t end = timer_monotonic_us();
    frame_stats.frames++;
    frame_stats.full_frames += full;
    frame_stats.slow_frames += end - begin > FRAME_MS * 1000;
    /* Preserve sub-millisecond work across frames without changing the ABI. */
    compose_us += composed - begin;
    present_us += end - composed;
    frame_stats.compose_ms += compose_us / 1000;
    frame_stats.present_ms += present_us / 1000;
    compose_us %= 1000;
    present_us %= 1000;
}
