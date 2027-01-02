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
            cursor_backup[y * CURSOR_SPAN + x] =
                fb->back[(size_t)(area.y + y) * fb->width + area.x + x];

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
            uint32_t *dst = &fb->back[(size_t)(area.y + y) * fb->width + area.x + x];
            if (alpha == 255) {
                *dst = color & 0xffffffu;
            } else {
                uint32_t d = *dst;
                unsigned t = alpha + (alpha >> 7);
                unsigned rb = ((d & 0xff00ffu) * (256u - t) + (color & 0xff00ffu) * t + 0x800080u) >> 8;
                unsigned g = ((d & 0x00ff00u) * (256u - t) + (color & 0x00ff00u) * t + 0x008000u) >> 8;
                *dst = (rb & 0xff00ffu) | (g & 0x00ff00u);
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
            fb->back[(size_t)(cursor_rect.y + y) * fb->width + cursor_rect.x +
                     x] = cursor_backup[y * CURSOR_SPAN + x];
    cursor_drawn = false;
}

/* Start at the highest opaque window covering the entire damage. Its two
 * rounded corner rows are not opaque. Most client updates never need to
 * touch the procedural wallpaper or any other window. */
static void repair(rect_t damage, window_t *first)
{
    for (window_t *w = wm_top(); w != first; w = w->below) {
        if (w->minimized || w->awaiting_frame || !wm_on_workspace(w) || damage.y < w->frame.y + 2)
            continue;
        rect_t r = rect_intersect(w->frame, damage);
        if (r.w == damage.w && r.h == damage.h) {
            first = w;
            break;
        }
    }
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
        if (w->needs_redraw || !wm_window_cached(w))
            wm_draw_window(w, damage);
        else {
            gfx_clip_push(damage);
            wm_blit_window(w);
            gfx_clip_pop();
        }
    }
    shell_damage_overlays(damage);
}

static void composite(bool full)
{
    rect_t exposed[16];
    size_t nexposed = wm_take_exposed(exposed, ARRAY_SIZE(exposed));
    if (full) {
        gfx_clip_reset();
        shell_draw_wallpaper();
        for (window_t *w = wm_bottom(); w; w = w->above)
            if (wm_on_workspace(w))
                wm_draw_window(w, w->frame);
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

void compositor_present(bool repaint, bool full)
{
    static uint32_t compose_us, present_us;
    uint32_t begin = timer_monotonic_us();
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
