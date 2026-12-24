/* Desktop environment: wallpaper and desktop icons, taskbar with status
 * tray, start menu, context menus, tooltips, the mouse cursor and the event
 * loop that ties the drivers, the window manager and the applications
 * together.
 *
 * Compositing works on damage: windows repaint themselves when their content
 * changes, and the whole screen is only repainted when the geometry changes
 * (a window opened, closed, moved or was minimised).  The cursor is painted
 * on top of the finished frame and lifted again afterwards, so moving the
 * mouse only uploads a few hundred pixels.  Overlays (menus, popups,
 * tooltips) are drawn last and hand their area back to the window manager
 * as an exposed rectangle when they close.
 */

#include <ciel/arch.h>
#include <ciel/audio.h>
#include <ciel/bus.h>
#include <ciel/desktop.h>
#include <ciel/fs.h>
#include <ciel/gfx.h>
#include <ciel/heap.h>
#include <ciel/input.h>
#include <ciel/io.h>
#include <ciel/kernel.h>
#include <ciel/mm.h>
#include <ciel/net.h>
#include <ciel/printf.h>
#include <ciel/process.h>
#include <ciel/sh.h>
#include <ciel/string.h>
#include <ciel/ui.h>
#include <ciel/user_window.h>

#define MENU_WIDTH      160
#define MENU_SUBMENU_W  220
#define MENU_ITEM_H     24
#define MENU_CAT_H      24
#define MENU_HEADER_H   38
#define MENU_MAX_CATS   8
#define MENU_MAX_ROWS   24
#define START_BUTTON_W  78
#define QUICK_COUNT     3
#define QUICK_ITEM_W    24
#define TASK_START_X    (START_BUTTON_W + 18 + QUICK_COUNT * QUICK_ITEM_W + 10)
#define TASK_BUTTON_W   148
#define CLOCK_WIDTH     56
#define TRAY_ICON_W     22
#define TRAY_MEMORY_W   38
#define TRAY_GAP        3
#define TRAY_WIDTH      (TRAY_ICON_W * 2 + TRAY_MEMORY_W + CLOCK_WIDTH + \
                         TRAY_GAP * 3 + 16)
#define NOTIFY_MS       2600
#define DOUBLE_CLICK_MS 450
#define TOOLTIP_DELAY   600

#define DESKTOP_MAX_ICONS 8
#define DESKTOP_CELL_W    86
#define DESKTOP_CELL_H    84

#define POPUP_MAX_ITEMS 12
#define POPUP_ITEM_H    22

#define PATH_TERMINAL "/apps/gui/terminal.elf"
#define PATH_FILES    "/apps/gui/explorer.elf"
#define PATH_TASKMGR  "/apps/gui/taskmgr.elf"
#define PATH_SETTINGS "/apps/gui/control_panel.elf"
#define PATH_ABOUT    "/apps/gui/about.elf"
#define PATH_SYSINFO  "/apps/gui/sysinfo.elf"
#define PATH_MEDIA    "/apps/gui/media_player.elf"

typedef struct {
    const char *path;
    const char *icon;
    const char *label;
} quick_item_t;

static const quick_item_t quick_items[QUICK_COUNT] = {
    { PATH_FILES,    "folder",   "Files" },
    { PATH_TERMINAL, "terminal", "Terminal" },
    { PATH_MEDIA,    "music",    "Media Player" },
};

typedef enum {
    ROW_APP = 0,
    ROW_CATEGORY,
    ROW_SEPARATOR,
    ROW_TASKMGR,
    ROW_RESTART,
    ROW_SHUTDOWN,
} menu_row_kind_t;

typedef struct {
    const char *name;
    icon_t      icon;
} menu_category_t;

typedef struct {
    menu_row_kind_t   kind;
    size_t            cat; /* ROW_CATEGORY: index into menu_cats */
    const app_entry_t *app; /* ROW_APP: the application          */
} menu_row_t;

typedef enum {
    TRAY_VOLUME,
    TRAY_NETWORK,
    TRAY_MEMORY,
    TRAY_CLOCK,
    TRAY_COUNT,
} tray_item_t;

typedef enum {
    ACT_NONE,
    ACT_LAUNCH,        /* arg: executable path */
    ACT_SHOW_DESKTOP,
    ACT_WIN_RESTORE,
    ACT_WIN_MINIMIZE,
    ACT_WIN_MAXIMIZE,
    ACT_WIN_CLOSE,
    ACT_TOGGLE_MUTE,
    ACT_RESTART,
    ACT_SHUTDOWN,
} action_t;

typedef struct {
    const char *label; /* NULL draws a separator */
    const char *icon;
    action_t    action;
    const char *arg;
} popup_item_t;

typedef enum {
    POPUP_NONE,
    POPUP_MENU,
    POPUP_CALENDAR,
} popup_kind_t;

static menu_category_t menu_cats[MENU_MAX_CATS];
static size_t          menu_cat_count;
static menu_row_t      menu_rows[MENU_MAX_ROWS];
static size_t          menu_row_count;

static bool   menu_open;
static int    menu_index;
static int    menu_app_index = -1;
static bool   taskbar_dirty = true;
static bool   menu_dirty    = true;
static char   notification[96];
static rect_t notification_rect;
static uint64_t notification_until;
static uint32_t last_clock_second = 0xFFFFFFFF;
static desktop_wallpaper_mode_t wallpaper_mode = DESKTOP_WALLPAPER_DEFAULT;
static color_t wallpaper_top = COLOR_DESKTOP_TOP;
static color_t wallpaper_bottom = COLOR_DESKTOP_BOTTOM;

/* Desktop shortcuts: apps whose manifest says desktop=1. */
static const app_entry_t *desktop_icons[DESKTOP_MAX_ICONS];
static size_t   desktop_icon_count;
static int      desktop_selected = -1;
static int      desktop_last_click = -1;
static uint64_t desktop_last_click_time;

/* Context menu or calendar, drawn above everything but the cursor. */
static popup_kind_t popup_kind;
static popup_item_t popup_items[POPUP_MAX_ITEMS];
static size_t       popup_count;
static int          popup_hot = -1;
static rect_t       popup_rect;
static window_t    *popup_window;
static bool         popup_dirty;

/* Tooltips: the hover target is an opaque id, the text is built lazily. */
static int      hover_target;
static uint64_t hover_since;
static bool     tooltip_visible;
static char     tooltip_text[72];
static rect_t   tooltip_rect;

static void launch_path(const char *path, bool single_instance);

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

/* Desktop icons */

static rect_t desktop_icon_rect(size_t index)
{
    rect_t space = wm_workspace();
    int rows = MAX(1, (space.h - 16) / DESKTOP_CELL_H);
    int col = (int)index / rows, row = (int)index % rows;
    return rect_make(10 + col * (DESKTOP_CELL_W + 6), 12 + row * DESKTOP_CELL_H,
                     DESKTOP_CELL_W, DESKTOP_CELL_H - 6);
}

static void build_desktop_icons(void)
{
    size_t count = 0;
    const app_entry_t *apps = apps_registry(&count);
    desktop_icon_count = 0;
    /* Keep a stable, task oriented order rather than the menu's. */
    static const char *const preferred[] = {
        PATH_FILES, PATH_TERMINAL, "/apps/gui/editor.elf", PATH_TASKMGR,
        PATH_SETTINGS,
    };
    for (size_t p = 0; p < ARRAY_SIZE(preferred); p++) {
        const app_entry_t *app = apps_find_path(preferred[p]);
        if (app && app->desktop && desktop_icon_count < DESKTOP_MAX_ICONS)
            desktop_icons[desktop_icon_count++] = app;
    }
    for (size_t i = 0; i < count && desktop_icon_count < DESKTOP_MAX_ICONS; i++) {
        bool listed = false;
        for (size_t j = 0; j < desktop_icon_count; j++)
            listed |= desktop_icons[j] == &apps[i];
        if (apps[i].desktop && !listed)
            desktop_icons[desktop_icon_count++] = &apps[i];
    }
}

static void shadow_text(int x, int y, const char *text, size_t n)
{
    gfx_text_n(x + 1, y + 1, text, n, RGB(0x08, 0x0b, 0x12));
    gfx_text_n(x, y, text, n, RGB(0xf2, 0xf4, 0xf8));
}

/* Labels wrap once at a space, then truncate to the cell width. */
static void draw_desktop_label(rect_t cell, const char *name, bool selected)
{
    size_t max = (size_t)(cell.w - 4) / FONT_W;
    size_t length = strlen(name);
    size_t first = length, second_start = length;
    if (length > max) {
        first = max;
        for (size_t i = max; i > 0; i--)
            if (name[i] == ' ') {
                first = i;
                break;
            }
        second_start = name[first] == ' ' ? first + 1 : first;
    }
    size_t second = MIN(length - second_start, max);
    int lines = second ? 2 : 1;
    int y = cell.y + 46;
    if (selected) {
        int w = (int)MAX(first, second) * FONT_W + 10;
        int px = cell.x + (cell.w - w) / 2;
        int ph = lines * FONT_H + 3;
        gfx_gradient_v(px + 1, y - 1, w - 2, ph,
                       RGB(0x56, 0x88, 0xde), RGB(0x3a, 0x69, 0xc2));
        gfx_hline(px + 1, y - 2, w - 2, RGB(0x2a, 0x52, 0x9c));
        gfx_hline(px + 1, y - 1 + ph, w - 2, RGB(0x2a, 0x52, 0x9c));
        gfx_vline(px, y - 1, ph, RGB(0x2a, 0x52, 0x9c));
        gfx_vline(px + w - 1, y - 1, ph, RGB(0x2a, 0x52, 0x9c));
    }
    shadow_text(cell.x + (cell.w - (int)first * FONT_W) / 2, y, name, first);
    if (second)
        shadow_text(cell.x + (cell.w - (int)second * FONT_W) / 2, y + FONT_H,
                    name + second_start, second);
}

static void draw_desktop_icons(void)
{
    for (size_t i = 0; i < desktop_icon_count; i++) {
        rect_t cell = desktop_icon_rect(i);
        if (rect_empty(rect_intersect(cell, gfx_clip_current())))
            continue;
        bool selected = (int)i == desktop_selected;
        if (selected)
            gfx_blend_rect(cell.x + (cell.w - 46) / 2, cell.y + 1, 46, 44,
                           RGB(0x88, 0xb8, 0xf6), 85);
        app_icon_draw(cell.x + (cell.w - 40) / 2, cell.y + 3, 40,
                      desktop_icons[i]);
        draw_desktop_label(cell, desktop_icons[i]->name, selected);
    }
}

static int desktop_icon_at(int x, int y)
{
    for (size_t i = 0; i < desktop_icon_count; i++)
        if (rect_contains(desktop_icon_rect(i), x, y))
            return (int)i;
    return -1;
}

static void desktop_select(int index)
{
    if (index == desktop_selected)
        return;
    if (desktop_selected >= 0)
        wm_expose_rect(desktop_icon_rect((size_t)desktop_selected));
    if (index >= 0)
        wm_expose_rect(desktop_icon_rect((size_t)index));
    desktop_selected = index;
}

/* Wallpaper */

/* Quarter-wave sine table: index 0..64 maps 0..pi/2, values in 0..1024. */
static const int16_t sin_quarter[65] = {
       0,   25,   50,   75,  100,  125,  150,  175,
     200,  224,  249,  273,  297,  321,  345,  368,
     392,  415,  438,  460,  483,  505,  526,  548,
     569,  590,  610,  630,  649,  669,  687,  706,
     724,  741,  758,  775,  791,  806,  822,  836,
     850,  864,  877,  890,  902,  913,  924,  935,
     945,  954,  963,  971,  978,  985,  992,  998,
    1003, 1008, 1012, 1015, 1018, 1020, 1022, 1023,
    1024,
};

/* Smoothly interpolated sine: angle in 0..4095 (full circle), output -1024..1024. */
static int sin_lut_fine(int angle12)
{
    angle12 &= 4095;
    int quad = angle12 >> 10;
    int pos = angle12 & 1023;
    if (quad & 1)
        pos = 1024 - pos;
    int idx = pos >> 4;
    int frac = pos & 15;
    int v0 = sin_quarter[idx];
    int v1 = idx < 64 ? sin_quarter[idx + 1] : v0;
    int val = v0 + (((v1 - v0) * frac) >> 4);
    return (quad & 2) ? -val : val;
}

static uint32_t isqrt_u32(uint32_t v)
{
    uint32_t res = 0, bit = 1u << 30;
    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static void blend_px(int x, int y, color_t color, uint8_t alpha)
{
    if (!alpha || !rect_contains(gfx_clip_current(), x, y))
        return;
    const fb_info_t *fb = gfx_info();
    uint32_t *p = fb->back + (size_t)y * fb->width + x;
    uint32_t d = *p;
    uint32_t nr = (RGB_R(color) * alpha + RGB_R(d) * (255 - alpha)) / 255;
    uint32_t ng = (RGB_G(color) * alpha + RGB_G(d) * (255 - alpha)) / 255;
    uint32_t nb = (RGB_B(color) * alpha + RGB_B(d) * (255 - alpha)) / 255;
    *p = RGB(nr, ng, nb);
}

/* Crisp anti-aliased light sans-serif "Ciel" wordmark beside the swallow. */
static void draw_wordmark_ring(int cx, int cy, int r8, int thick8,
                               int gap_x, int gap_y0, int gap_y1,
                               color_t color, int opacity)
{
    int rad = (r8 + thick8) / 8 + 2;
    for (int dy = -rad; dy <= rad; dy++) {
        for (int dx = -rad; dx <= rad; dx++) {
            if (gap_x && dx > gap_x && dy >= gap_y0 && dy <= gap_y1)
                continue;
            int dist8 = (int)isqrt_u32((uint32_t)((dx * 8) * (dx * 8) +
                                                  (dy * 8) * (dy * 8)));
            int diff = dist8 - r8;
            if (diff < 0)
                diff = -diff;
            int cov = thick8 + 4 - diff;
            if (cov > 0) {
                if (cov > 8)
                    cov = 8;
                blend_px(cx + dx, cy + dy, color,
                         (uint8_t)(cov * opacity / 8));
            }
        }
    }
}

static void draw_wordmark_bar(int x0, int y0, int w, int h, color_t color,
                              int opacity)
{
    for (int y = y0; y < y0 + h; y++)
        for (int x = x0; x < x0 + w; x++)
            blend_px(x, y, color, (uint8_t)opacity);
}

static void draw_wallpaper_logo(rect_t space)
{
    int bx = space.w - 154;
    int by = space.h - 92;
    if (bx < 120 || by < 80)
        return;

    rect_t logo_area = rect_make(bx, by, 146, 62);
    if (rect_empty(rect_intersect(logo_area, gfx_clip_current())))
        return;

    widget_icon_name(bx, by + 4, 48, "ciel_white");

    color_t ink = RGB(0xf0, 0xf6, 0xff);
    int op = 230;
    int ox = bx + 58;
    int base = by + 44;

    /* 'C' */
    draw_wordmark_ring(ox + 12, base - 13, 96, 8, 5, -7, 7, ink, op);
    /* 'i' */
    draw_wordmark_bar(ox + 29, base - 19, 2, 19, ink, op);
    draw_wordmark_ring(ox + 30, base - 24, 4, 8, 0, 0, 0, ink, op);
    /* 'e' */
    draw_wordmark_ring(ox + 45, base - 9, 64, 8, 3, 2, 7, ink, op);
    draw_wordmark_bar(ox + 38, base - 10, 13, 2, ink, op);
    /* 'l' */
    draw_wordmark_bar(ox + 58, base - 27, 2, 27, ink, op);

    rect_t dirty = rect_intersect(logo_area, gfx_clip_current());
    if (!rect_empty(dirty))
        gfx_mark_dirty(dirty.x, dirty.y, dirty.w, dirty.h);
}

static void draw_wallpaper_art(rect_t space)
{
    const fb_info_t *fb = gfx_info();
    rect_t area = rect_intersect(space, gfx_clip_current());
    if (rect_empty(area) || space.w <= 0 || space.h <= 0)
        return;

    /* Early-2000s sapphire-to-sky gradient with sub-pixel anti-aliased silk
     * ribbon waves and translucent satin veils, computed directly over the
     * clipped damage rect in integer arithmetic (zero heap allocation). */
    int w = space.w, h = space.h;
    int16_t wave1[64], wave2[64], wave3[64], wave4[64];
    int16_t thick1[64], thick2[64];

    for (int x0 = area.x; x0 < area.x + area.w; x0 += 64) {
        int cw = MIN(64, area.x + area.w - x0);
        for (int i = 0; i < cw; i++) {
            int x = x0 + i;
            int t = (x * 4096) / w;
            /* Sub-pixel Y positions in 1/16 px units with smooth 12-bit sine */
            int s1 = sin_lut_fine(-608 + (t * 238) / 256);
            int s2 = sin_lut_fine(352 + (t * 176) / 256);
            int s3 = sin_lut_fine(-192 + (t * 212) / 256);
            int s4 = sin_lut_fine(96 + (t * 196) / 256);
            wave1[i] = (int16_t)(((778 * h) / 1000) * 16 +
                                 (s1 * 116 * h * 16) / 1024000);
            wave2[i] = (int16_t)(((822 * h) / 1000) * 16 +
                                 (s2 * 76 * h * 16) / 1024000);
            wave3[i] = (int16_t)(((792 * h) / 1000) * 16 +
                                 (s3 * 98 * h * 16) / 1024000);
            wave4[i] = (int16_t)(((892 * h) / 1000) * 16 +
                                 (s4 * 62 * h * 16) / 1024000);
            int b1 = 76 + (sin_lut_fine((t * 180) / 256) * 34) / 1024;
            int b2 = 52 + (sin_lut_fine(1024 + (t * 140) / 256) * 24) / 1024;
            thick1[i] = (int16_t)(CLAMP(b1, 36, 128) * 16);
            thick2[i] = (int16_t)(CLAMP(b2, 26, 96) * 16);
        }

        for (int y = area.y; y < area.y + area.h; y++) {
            uint32_t *row = fb->back + (size_t)y * fb->width + x0;
            int y16 = y << 4;
            int ty = (y * 256) / h;
            /* Deep sapphire upper desktop brightening smoothly into cerulean
             * sky across the lower half. */
            int ty2 = (ty * ty) >> 8;
            int v = (ty * 3 + ty2 * 5) >> 3;
            int lr = 12 + (82 * v) / 256;
            int lg = 38 + (108 * v) / 256;
            int lb = 100 + (120 * v) / 256;
            int rr = 34 + (78 * v) / 256;
            int rg = 76 + (86 * v) / 256;
            int rb = 156 + (74 * v) / 256;

            for (int i = 0; i < cw; i++) {
                int x = x0 + i;
                int tx = (x * 256) / w;
                int r = lr + ((rr - lr) * tx) / 256;
                int g = lg + ((rg - lg) * tx) / 256;
                int b = lb + ((rb - lb) * tx) / 256;

                int glow = 0;

                /* Wave 1: broad sweeping satin ribbon + smooth white filament */
                int d1 = y16 - wave1[i];
                int ad1 = d1 < 0 ? -d1 : d1;
                int th1 = thick1[i];
                if (ad1 < th1) {
                    int f = (th1 - ad1) >> 4;
                    int tb = th1 >> 4;
                    glow += (f * f * (d1 >= 0 ? 112 : 42)) / (tb * tb);
                }
                if (ad1 < 28) {
                    int f = 28 - ad1;
                    glow += (f * f * 155) / (28 * 28);
                }

                /* Wave 2: crossing lower silk ribbon + crisp specular edge */
                int d2 = y16 - wave2[i];
                int ad2 = d2 < 0 ? -d2 : d2;
                int th2 = thick2[i];
                if (ad2 < th2) {
                    int f = (th2 - ad2) >> 4;
                    int tb = th2 >> 4;
                    glow += (f * f * (d2 <= 0 ? 86 : 34)) / (tb * tb);
                }
                if (ad2 < 24) {
                    int f = 24 - ad2;
                    glow += (f * f * 135) / (24 * 24);
                }

                /* Wave 3: delicate secondary satin fold nested between ribbons */
                int d3 = y16 - wave3[i];
                int ad3 = d3 < 0 ? -d3 : d3;
                if (ad3 < 640) {
                    int f = (640 - ad3) >> 4;
                    glow += (f * f * 58) / (40 * 40);
                }

                /* Wave 4: soft atmospheric ice-blue glow along lower horizon */
                int d4 = y16 - wave4[i];
                int ad4 = d4 < 0 ? -d4 : d4;
                if (ad4 < 1440) {
                    int f = (1440 - ad4) >> 4;
                    glow += (f * f * 56) / (90 * 90);
                }

                if (glow > 0) {
                    if (glow > 235)
                        glow = 235;
                    r += ((245 - r) * glow) >> 8;
                    g += ((250 - g) * glow) >> 8;
                    b += ((255 - b) * glow) >> 8;
                }
                row[i] = RGB(r, g, b);
            }
        }
    }
    gfx_mark_dirty(area.x, area.y, area.w, area.h);
    draw_wallpaper_logo(space);
}

/* Callers set the clip: the full workspace for a full repaint, or a single
 * exposed rect when repairing the area a moved/closed/minimised window
 * uncovered. */
static void draw_wallpaper(void)
{
    rect_t space = wm_workspace();

    if (wallpaper_mode == DESKTOP_WALLPAPER_SOLID)
        gfx_fill_rect(0, 0, space.w, space.h, wallpaper_top);
    else if (wallpaper_mode == DESKTOP_WALLPAPER_GRADIENT)
        gfx_gradient_v(0, 0, space.w, space.h, wallpaper_top,
                       wallpaper_bottom);
    else
        draw_wallpaper_art(space);
    draw_desktop_icons();
}

void desktop_set_wallpaper(desktop_wallpaper_mode_t mode, color_t top,
                           color_t bottom)
{
    wallpaper_mode = mode;
    wallpaper_top = top;
    wallpaper_bottom = bottom;
    bus_publish(&(bus_event_t){ BUS_WALLPAPER_CHANGED, mode, top, bottom });
    wm_invalidate_all();
}

desktop_wallpaper_mode_t desktop_wallpaper_mode(void)
{
    return wallpaper_mode;
}

/* Taskbar */

static rect_t taskbar_rect(void)
{
    return rect_make(0, gfx_height() - TASKBAR_HEIGHT, gfx_width(),
                     TASKBAR_HEIGHT);
}

static rect_t start_button_rect(void)
{
    rect_t bar = taskbar_rect();
    return rect_make(bar.x + 3, bar.y + 3, START_BUTTON_W,
                     TASKBAR_HEIGHT - 6);
}

static rect_t quick_button_rect(size_t index)
{
    rect_t bar = taskbar_rect();
    int x = START_BUTTON_W + 18 + (int)index * QUICK_ITEM_W;
    return rect_make(x, bar.y + 4, QUICK_ITEM_W - 2, TASKBAR_HEIGHT - 8);
}

static rect_t task_button_rect(size_t index)
{
    rect_t bar   = taskbar_rect();
    int    start = TASK_START_X;
    int    width = TASK_BUTTON_W;
    int    avail = bar.w - start - TRAY_WIDTH - 8;
    size_t count = wm_count();
    if (count && (int)(count * (size_t)(width + 4)) > avail)
        width = MAX(70, avail / (int)count - 4);
    return rect_make(start + (int)index * (width + 4), bar.y + 4, width,
                     TASKBAR_HEIGHT - 8);
}

static bool task_button_visible(rect_t r)
{
    return r.x + r.w <= gfx_width() - TRAY_WIDTH - 4;
}

static rect_t tray_rect(void)
{
    rect_t bar = taskbar_rect();
    return rect_make(bar.w - TRAY_WIDTH - 2, bar.y + 3, TRAY_WIDTH,
                     TASKBAR_HEIGHT - 6);
}

static rect_t tray_item_rect(tray_item_t item)
{
    static const int widths[TRAY_COUNT] = {
        TRAY_ICON_W, TRAY_ICON_W, TRAY_MEMORY_W, CLOCK_WIDTH,
    };
    rect_t tray = tray_rect();
    int x = tray.x + 6;
    for (int i = 0; i < (int)item; i++)
        x += widths[i] + TRAY_GAP;
    if (item == TRAY_CLOCK)
        x += 4;
    return rect_make(x, tray.y + 1, widths[item], tray.h - 2);
}

static bool network_online(void)
{
    return net_available() && net_config()->configured;
}

static void memory_usage(uint32_t *used_kib, uint32_t *total_kib)
{
    *total_kib = (uint32_t)(pmm_total_bytes() / 1024);
    *used_kib = (uint32_t)(pmm_used_bytes() / 1024);
}

static void format_clock(char *buf, size_t size)
{
    rtc_time_t now;
    rtc_read(&now);
    if (now.valid) {
        ksnprintf(buf, size, "%02u:%02u", now.hour, now.minute);
    } else {
        uint32_t s = (uint32_t)(timer_ticks() / 1000);
        ksnprintf(buf, size, "%02u:%02u", (s / 3600) % 100, (s / 60) % 60);
    }
}

/* Rounded 2px early-2000s glossy pill button. */
static void draw_glossy_pill(rect_t r, color_t top, color_t bot,
                             color_t shine, color_t border)
{
    if (r.w < 4 || r.h < 4)
        return;
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, r.h - 2, top, bot);
    gfx_hline(r.x + 2, r.y + 1, r.w - 4, shine);
    gfx_hline(r.x + 2, r.y, r.w - 4, border);
    gfx_hline(r.x + 2, r.y + r.h - 1, r.w - 4, border);
    gfx_vline(r.x, r.y + 2, r.h - 4, border);
    gfx_vline(r.x + r.w - 1, r.y + 2, r.h - 4, border);
    gfx_pixel(r.x + 1, r.y + 1, border);
    gfx_pixel(r.x + r.w - 2, r.y + 1, border);
    gfx_pixel(r.x + 1, r.y + r.h - 2, border);
    gfx_pixel(r.x + r.w - 2, r.y + r.h - 2, border);
}

static void draw_bevel_divider(int x, int y, int h)
{
    gfx_vline(x, y, h, RGB(0x6e, 0x86, 0xaa));
    gfx_vline(x + 1, y, h, RGB(0xe8, 0xf0, 0xfc));
}

static void draw_grip_dots(int x, int y)
{
    for (int row = 0; row < 4; row++) {
        for (int col = 0; col < 2; col++) {
            int dx = x + col * 4;
            int dy = y + row * 4;
            gfx_pixel(dx, dy, RGB(0x5b, 0x72, 0x98));
            gfx_pixel(dx + 1, dy + 1, RGB(0xf2, 0xf7, 0xff));
        }
    }
}

static void draw_tray(void)
{
    rect_t tray = tray_rect();
    draw_bevel_divider(tray.x, tray.y + 2, tray.h - 4);

    rect_t vol = tray_item_rect(TRAY_VOLUME);
    widget_icon(vol.x + 3, vol.y + (vol.h - 16) / 2, 16,
                !audio_available() || audio_is_muted() ? ICON_VOLUME_MUTE
                                                       : ICON_VOLUME);

    rect_t net = tray_item_rect(TRAY_NETWORK);
    widget_icon(net.x + 3, net.y + (net.h - 16) / 2, 16,
                network_online() ? ICON_NETWORK : ICON_NETWORK_OFF);

    rect_t mem = tray_item_rect(TRAY_MEMORY);
    uint32_t used, total;
    memory_usage(&used, &total);
    int gauge_w = mem.w - 6, gauge_h = 8;
    int gx = mem.x + 3, gy = mem.y + (mem.h - gauge_h) / 2;
    int fill = total ? (int)((uint64_t)used * (gauge_w - 2) / total) : 0;
    color_t level = used * 10 >= total * 9 ? COLOR_DANGER :
                    used * 4 >= total * 3 ? RGB(0xe0, 0x9a, 0x38) : COLOR_OK;
    gfx_fill_rect(gx, gy, gauge_w, gauge_h, RGB(0xe6, 0xee, 0xf8));
    gfx_fill_rect(gx + 1, gy + 1, CLAMP(fill, 1, gauge_w - 2), gauge_h - 2,
                  level);
    gfx_rect(gx, gy, gauge_w, gauge_h, RGB(0x6c, 0x84, 0xa8));

    char clock[16];
    format_clock(clock, sizeof(clock));
    rect_t c = tray_item_rect(TRAY_CLOCK);
    draw_bevel_divider(c.x - 4, c.y + 2, c.h - 4);
    if (popup_kind == POPUP_CALENDAR)
        draw_glossy_pill(c, RGB(0xc4, 0xd8, 0xf6), RGB(0x9b, 0xbc, 0xe9),
                         RGB(0xec, 0xf5, 0xff), RGB(0x4e, 0x76, 0xb2));
    widget_text_centered(c, clock, COLOR_TEXT_DARK);
}

static void draw_taskbar(void)
{
    rect_t bar = taskbar_rect();

    gfx_clip_reset();
    gfx_clip_push(bar);

    /* Early-2000s glossy ice-silver taskbar gradient matching ref.png */
    int mid = bar.h / 2;
    gfx_gradient_v(bar.x, bar.y + 2, bar.w, mid - 2,
                   RGB(0xd8, 0xe4, 0xf4), RGB(0xbc, 0xcf, 0xea));
    gfx_gradient_v(bar.x, bar.y + mid, bar.w, bar.h - mid - 1,
                   RGB(0xb3, 0xc7, 0xe6), RGB(0x9c, 0xb4, 0xd8));
    gfx_hline(bar.x, bar.y, bar.w, COLOR_TASKBAR_EDGE);
    gfx_hline(bar.x, bar.y + 1, bar.w, RGB(0xf0, 0xf6, 0xff));
    gfx_hline(bar.x, bar.y + bar.h - 1, bar.w, RGB(0x73, 0x8f, 0xba));

    /* Glossy sky-blue Start button with Ciel swallow emblem */
    rect_t start = start_button_rect();
    if (menu_open) {
        draw_glossy_pill(start, RGB(0x46, 0x72, 0xc0), RGB(0x27, 0x4b, 0x8e),
                         RGB(0x7a, 0xa2, 0xe0), RGB(0x1f, 0x3b, 0x72));
        widget_icon_name(start.x + 6, start.y + (start.h - 16) / 2, 16,
                         "ciel_white");
    } else {
        draw_glossy_pill(start, RGB(0xf0, 0xf7, 0xff), RGB(0x88, 0xb2, 0xea),
                         RGB(0xff, 0xff, 0xff), RGB(0x46, 0x70, 0xb0));
        gfx_gradient_v(start.x + 2, start.y + start.h / 2, start.w - 4,
                       start.h - start.h / 2 - 1,
                       RGB(0xa6, 0xc8, 0xf2), RGB(0x86, 0xb0, 0xe8));
        widget_icon(start.x + 6, start.y + (start.h - 16) / 2, 16, ICON_CIEL);
    }
    gfx_text(start.x + 27, start.y + (start.h - FONT_H) / 2, "Start",
             menu_open ? RGB(0xff, 0xff, 0xff) : RGB(0x0c, 0x22, 0x52));

    /* Early-2000s grip dots + Quick Launch icons + divider */
    draw_grip_dots(start.x + start.w + 5, bar.y + 7);
    for (size_t i = 0; i < QUICK_COUNT; i++) {
        rect_t q = quick_button_rect(i);
        widget_icon_name(q.x + (q.w - 16) / 2, q.y + (q.h - 16) / 2, 16,
                         quick_items[i].icon);
    }
    draw_bevel_divider(TASK_START_X - 6, bar.y + 5, bar.h - 10);

    /* One rounded glossy button per window, highlighting the focused one. */
    window_t *focused = wm_focused();
    size_t    index   = 0;
    for (window_t *w = wm_bottom(); w; w = w->above, index++) {
        rect_t r = task_button_rect(index);
        if (!task_button_visible(r))
            break;
        bool active = (w == focused) && !w->minimized;
        if (active) {
            draw_glossy_pill(r, RGB(0xc4, 0xd8, 0xf5), RGB(0x98, 0xba, 0xe8),
                             RGB(0xeb, 0xf4, 0xff), RGB(0x4d, 0x75, 0xb2));
        } else {
            draw_glossy_pill(r, RGB(0xf0, 0xf4, 0xfa), RGB(0xc9, 0xd6, 0xe8),
                             RGB(0xff, 0xff, 0xff), RGB(0x82, 0x97, 0xb5));
        }
        if (!w->icon_name ||
            !widget_icon_name(r.x + 5, r.y + (r.h - 16) / 2, 16, w->icon_name))
            widget_icon(r.x + 5, r.y + (r.h - 16) / 2, 16, ICON_APP);

        gfx_clip_push(rect_make(r.x + 25, r.y, r.w - 30, r.h));
        gfx_text(r.x + 26, r.y + (r.h - FONT_H) / 2, w->title,
                 w->minimized ? COLOR_TEXT_DIM : COLOR_TEXT_DARK);
        gfx_clip_pop();
    }

    draw_tray();
    gfx_clip_pop();
    taskbar_dirty = false;
}

/* Start menu */

static void menu_rebuild_rows(void);

/* Group the registered applications into categories, in first-seen order,
 * and select the first category so its submenu is immediately visible. */
static void build_menu(void)
{
    size_t             app_count = 0;
    const app_entry_t *apps      = apps_registry(&app_count);

    menu_cat_count = 0;
    for (size_t i = 0; i < app_count; i++) {
        const char *name = apps[i].category ? apps[i].category : "Other";
        size_t      c;
        for (c = 0; c < menu_cat_count; c++)
            if (strcmp(menu_cats[c].name, name) == 0)
                break;
        if (c < menu_cat_count || menu_cat_count >= MENU_MAX_CATS)
            continue;
        menu_cats[menu_cat_count] =
            (menu_category_t){ name, ICON_MENU_FOLDER };
        menu_cat_count++;
    }
    menu_rebuild_rows();
}

/* The n-th application registered under category `cat`, or SIZE_MAX. */
static size_t cat_app_at(size_t cat, size_t n)
{
    size_t             app_count = 0;
    const app_entry_t *apps      = apps_registry(&app_count);
    const char        *name      = menu_cats[cat].name;

    for (size_t i = 0; i < app_count; i++) {
        const char *app_cat = apps[i].category ? apps[i].category : "Other";
        if (strcmp(app_cat, name) == 0 && n-- == 0)
            return i;
    }
    return SIZE_MAX;
}

/* Rebuild the flat list of visible rows: the categories, then the system
 * actions at the bottom. Applications are drawn in the right-hand submenu
 * instead of being inserted into this list. */
static void menu_rebuild_rows(void)
{
    menu_row_count = 0;
    for (size_t c = 0; c < menu_cat_count; c++) {
        menu_rows[menu_row_count++] = (menu_row_t){ ROW_CATEGORY, c, NULL };
    }
    menu_rows[menu_row_count++] = (menu_row_t){ ROW_SEPARATOR, 0, NULL };
    if (apps_find_path(PATH_TASKMGR))
        menu_rows[menu_row_count++] = (menu_row_t){ ROW_TASKMGR, 0, NULL };
    menu_rows[menu_row_count++] = (menu_row_t){ ROW_RESTART, 0, NULL };
    menu_rows[menu_row_count++] = (menu_row_t){ ROW_SHUTDOWN, 0, NULL };
}

static int menu_row_height(const menu_row_t *row)
{
    switch (row->kind) {
    case ROW_CATEGORY:
        return MENU_CAT_H;
    case ROW_SEPARATOR:
        return 9;
    default:
        return MENU_ITEM_H;
    }
}

static int menu_height(void)
{
    int height = MENU_HEADER_H + 8;
    for (size_t i = 0; i < menu_row_count; i++)
        height += menu_row_height(&menu_rows[i]);
    int app_count = 0;
    for (size_t c = 0; c < menu_cat_count; c++) {
        int count = 0;
        for (size_t n = 0; cat_app_at(c, n) != SIZE_MAX; n++)
            count++;
        if (count > app_count)
            app_count = count;
    }
    int submenu_height = MENU_HEADER_H + 6 + app_count * MENU_ITEM_H + 8;
    if (submenu_height > height)
        height = submenu_height;
    return height + 6;
}

static rect_t menu_rect(void)
{
    int h = menu_height();
    return rect_make(4, gfx_height() - TASKBAR_HEIGHT - h,
                     MENU_WIDTH + MENU_SUBMENU_W, h);
}

/* The menu frame is kept exact so dismissing it repaints only its bounds. */
static rect_t menu_frame_rect(void)
{
    return menu_rect();
}

static rect_t menu_item_rect(size_t index)
{
    rect_t r = menu_rect();
    int    y = r.y + MENU_HEADER_H + 6;
    for (size_t i = 0; i < index && i < menu_row_count; i++)
        y += menu_row_height(&menu_rows[i]);
    return rect_make(r.x + 4, y, MENU_WIDTH - 8,
                     menu_row_height(&menu_rows[index]));
}

static rect_t menu_app_rect(size_t index)
{
    rect_t r = menu_rect();
    return rect_make(r.x + MENU_WIDTH + 4,
                     r.y + MENU_HEADER_H + 6 + (int)index * MENU_ITEM_H,
                     MENU_SUBMENU_W - 8, MENU_ITEM_H);
}

static void draw_menu_row(size_t i, rect_t item, bool selected)
{
    const menu_row_t *row = &menu_rows[i];

    if (row->kind == ROW_CATEGORY) {
        if (selected) {
            gfx_gradient_v(item.x, item.y, item.w, item.h,
                           RGB(0x55, 0x85, 0xdb), RGB(0x3a, 0x67, 0xbe));
            gfx_rect(item.x, item.y, item.w, item.h, RGB(0x2f, 0x55, 0xa0));
        }
        widget_icon(item.x + 8, item.y + (item.h - 16) / 2, 16,
                    menu_cats[row->cat].icon);
        gfx_char(item.x + item.w - 16, item.y + (item.h - FONT_H) / 2,
                 '\x10', selected ? RGB(0xff, 0xff, 0xff) : COLOR_ACCENT);
        gfx_text(item.x + 34, item.y + (item.h - FONT_H) / 2,
                 menu_cats[row->cat].name,
                 selected ? RGB(0xff, 0xff, 0xff) : COLOR_TEXT);
        return;
    }

    const char *label;
    bool        indented = row->kind == ROW_APP;

    if (selected) {
        gfx_gradient_v(item.x, item.y, item.w, item.h,
                       RGB(0x55, 0x85, 0xdb), RGB(0x3a, 0x67, 0xbe));
        gfx_rect(item.x, item.y, item.w, item.h, RGB(0x2f, 0x55, 0xa0));
    }
    int ix = item.x + (indented ? 24 : 8);
    int tx = item.x + (indented ? 50 : 34);
    if (row->kind == ROW_APP) {
        label = row->app->name;
        app_icon_draw(ix, item.y + (item.h - 16) / 2, 16, row->app);
    } else {
        icon_t icon = row->kind == ROW_TASKMGR ? ICON_TASKMGR :
                      row->kind == ROW_RESTART ? ICON_RESTART : ICON_POWER;
        label = row->kind == ROW_TASKMGR ? "Task Manager" :
                row->kind == ROW_RESTART ? "Restart" : "Shut Down";
        widget_icon(ix, item.y + (item.h - 16) / 2, 16, icon);
    }
    gfx_text(tx, item.y + (item.h - FONT_H) / 2, label,
             selected ? RGB(0xff, 0xff, 0xff) : COLOR_TEXT);
}

static void draw_menu_submenu(void)
{
    if (menu_index < 0 || menu_index >= (int)menu_row_count ||
        menu_rows[menu_index].kind != ROW_CATEGORY)
        return;

    size_t cat = menu_rows[menu_index].cat;
    size_t app_count = 0;
    const app_entry_t *apps = apps_registry(&app_count);
    size_t n = 0;
    for (;;) {
        size_t app_i = cat_app_at(cat, n);
        if (app_i == SIZE_MAX)
            break;
        rect_t item = menu_app_rect(n);
        const app_entry_t *app = &apps[app_i];
        bool selected = (int)n == menu_app_index;
        if (selected) {
            gfx_gradient_v(item.x, item.y, item.w, item.h,
                           RGB(0x55, 0x85, 0xdb), RGB(0x3a, 0x67, 0xbe));
            gfx_rect(item.x, item.y, item.w, item.h, RGB(0x2f, 0x55, 0xa0));
        }
        app_icon_draw(item.x + 8, item.y + (item.h - 16) / 2, 16, app);
        gfx_text(item.x + 34, item.y + (item.h - FONT_H) / 2, app->name,
                 selected ? RGB(0xff, 0xff, 0xff) : COLOR_TEXT);
        n++;
    }
}

static void draw_menu(void)
{
    if (!menu_open)
        return;

    rect_t r = menu_rect();
    gfx_clip_reset();

    gfx_clip_push(r);
    widget_panel(r, RGB(0xe8, 0xef, 0xf8), RGB(0x3b, 0x5c, 0x98));
    gfx_fill_rect(r.x + MENU_WIDTH + 1, r.y + MENU_HEADER_H,
                  MENU_SUBMENU_W - 3, r.h - MENU_HEADER_H - 2,
                  RGB(0xff, 0xff, 0xff));
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, MENU_HEADER_H - 1,
                   RGB(0x74, 0x95, 0xc9), RGB(0x43, 0x63, 0x9d));
    gfx_hline(r.x + 1, r.y + 1, r.w - 2, RGB(0xa8, 0xc3, 0xe8));
    gfx_hline(r.x + 1, r.y + MENU_HEADER_H - 1, r.w - 2,
              RGB(0x2e, 0x4b, 0x80));
    widget_icon(r.x + 8, r.y + 3, 32, ICON_USER);
    gfx_text(r.x + 48, r.y + 4, CIEL_DEFAULT_USER,
             RGB(0xff, 0xff, 0xff));
    gfx_text(r.x + 48, r.y + 19, CIEL_NAME " " CIEL_VERSION,
             RGB(0xd2, 0xe2, 0xf8));
    gfx_vline(r.x + MENU_WIDTH, r.y + MENU_HEADER_H,
              r.h - MENU_HEADER_H - 2, RGB(0xb8, 0xc8, 0xde));

    for (size_t i = 0; i < menu_row_count; i++) {
        rect_t item = menu_item_rect(i);
        if (menu_rows[i].kind == ROW_SEPARATOR) {
            gfx_hline(item.x + 6, item.y + 4, item.w - 12,
                      RGB(0xb4, 0xc4, 0xdc));
            gfx_hline(item.x + 6, item.y + 5, item.w - 12,
                      RGB(0xf8, 0xfa, 0xff));
            continue;
        }
        draw_menu_row(i, item, (int)i == menu_index);
    }
    draw_menu_submenu();

    gfx_clip_pop();
    menu_dirty = false;
}

static void tooltip_hide(void);
static void popup_close(void);

static void menu_toggle(void)
{
    menu_open = !menu_open;
    if (menu_open) {
        popup_close();
        tooltip_hide();
        menu_index = 0;
        menu_app_index = -1;
        menu_dirty = true;
    } else {
        wm_expose_rect(menu_frame_rect());
    }
    taskbar_dirty = true;
}

static void menu_move(int delta)
{
    if (menu_row_count == 0)
        return;
    int index = menu_index;
    for (int guard = 0; guard < (int)menu_row_count * 2; guard++) {
        index += delta;
        if (index < 0)
            index = (int)menu_row_count - 1;
        if (index >= (int)menu_row_count)
            index = 0;
        if (menu_rows[index].kind != ROW_SEPARATOR)
            break;
    }
    menu_index = index;
    menu_app_index = -1;
    menu_dirty = true;
}

static int menu_app_count(size_t cat)
{
    int count = 0;
    for (size_t n = 0; cat_app_at(cat, n) != SIZE_MAX; n++)
        count++;
    return count;
}

static void menu_move_app(int delta)
{
    if (menu_index < 0 || menu_index >= (int)menu_row_count ||
        menu_rows[menu_index].kind != ROW_CATEGORY)
        return;
    int count = menu_app_count(menu_rows[menu_index].cat);
    if (count == 0)
        return;
    int index = menu_app_index + delta;
    if (index < 0)
        index = count - 1;
    if (index >= count)
        index = 0;
    menu_app_index = index;
    menu_dirty = true;
}

/* Launching */

/* The window belonging to a running instance of `path`, or NULL. */
static window_t *window_for_path(const char *path)
{
    for (window_t *w = wm_top(); w; w = w->below) {
        const char *running = process_path(desktop_user_window_pid(w));
        if (running && strcmp(running, path) == 0)
            return w;
    }
    return NULL;
}

/* Tools such as the Task Manager and Settings are single instance: asking
 * for them again just brings the open window forward. */
static void launch_path(const char *path, bool single_instance)
{
    const app_entry_t *app = apps_find_path(path);
    const char *name = app ? app->name : path;
    if (single_instance) {
        window_t *existing = window_for_path(path);
        if (existing) {
            wm_focus(existing);
            taskbar_dirty = true;
            return;
        }
    }
    fs_node_t *file;
    if (!path || fs_resolve(fs_root(), path, &file) != FS_OK ||
        file->type != FS_FILE || !file->data) {
        desktop_notify("%s is not installed", name);
        return;
    }
    const char *argv[] = { path };
    process_info_t list[PROCESS_MAX];
    size_t live = 0, count = process_list(list, PROCESS_MAX);
    for (size_t i = 0; i < count; i++)
        live += list[i].state != PROCESS_EXITED;
    int pid = process_spawn(file->data, fs_size(file), 1, argv);
    if (pid >= 0)
        desktop_notify("Starting %s", name);
    else if (live >= PROCESS_MAX)
        desktop_notify("Cannot start %s: all %u task slots are busy", name,
                       (uint32_t)PROCESS_MAX);
    else
        desktop_notify("Cannot start %s: not enough memory", name);
}

static bool single_instance_path(const char *path)
{
    return strcmp(path, PATH_TASKMGR) == 0 ||
           strcmp(path, PATH_SETTINGS) == 0 ||
           strcmp(path, PATH_ABOUT) == 0 ||
           strcmp(path, PATH_SYSINFO) == 0;
}

static void launch_program(const app_entry_t *app)
{
    if (!app || !app->path) {
        desktop_notify("Executable unavailable");
        return;
    }
    launch_path(app->path, single_instance_path(app->path));
}

static void menu_close_and_launch(const app_entry_t *app)
{
    menu_open = false;
    wm_expose_rect(menu_frame_rect());
    taskbar_dirty = true;
    launch_program(app);
}

static void menu_activate(size_t index)
{
    if (index >= menu_row_count)
        return;
    menu_row_t *row = &menu_rows[index];

    switch (row->kind) {
    case ROW_APP:
        menu_close_and_launch(row->app);
        break;
    case ROW_CATEGORY:
        menu_app_index = 0;
        menu_dirty = true;
        break;
    case ROW_TASKMGR:
        menu_close_and_launch(apps_find_path(PATH_TASKMGR));
        break;
    case ROW_RESTART:
        desktop_shutdown(true);
        break;
    case ROW_SHUTDOWN:
        desktop_shutdown(false);
        break;
    case ROW_SEPARATOR:
        break;
    }
}

/* Notifications */

/* desktop_notify() itself is variadic and so cannot be forwarded through a
 * plain function pointer; native apps format locally (they link printf.c
 * directly) and reach the notification banner through this instead. */
void desktop_notify_str(const char *text)
{
    if (notification[0])
        wm_expose_rect(notification_rect);
    strlcpy(notification, text, sizeof(notification));
    notification_until = timer_ticks() + NOTIFY_MS;
    int width = gfx_text_width(notification) + 48;
    notification_rect = rect_make((gfx_width() - width) / 2,
                                  gfx_height() - TASKBAR_HEIGHT - 52, width, 32);
    wm_expose_rect(notification_rect);
    klog("[note] %s\n", notification);
}

void desktop_notify(const char *fmt, ...)
{
    char    buf[sizeof(notification)];
    va_list ap;
    va_start(ap, fmt);
    kvsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    desktop_notify_str(buf);
}

static void draw_notification(void)
{
    if (!notification[0])
        return;
    rect_t r = notification_rect;
    gfx_clip_reset();
    widget_panel(r, COLOR_PANEL_LIGHT, COLOR_ACCENT);
    widget_icon(r.x + 8, r.y + 8, 16, ICON_INFO);
    widget_text_centered(rect_make(r.x + 24, r.y, r.w - 32, r.h),
                         notification, COLOR_TEXT);
}

/* Popups: context menus and the calendar */

static void popup_close(void)
{
    if (popup_kind == POPUP_NONE)
        return;
    bool calendar = popup_kind == POPUP_CALENDAR;
    popup_kind = POPUP_NONE;
    popup_window = NULL;
    popup_hot = -1;
    wm_expose_rect(popup_rect);
    if (calendar)
        taskbar_dirty = true;
}

static void popup_add(const char *label, const char *icon, action_t action,
                      const char *arg)
{
    if (popup_count < POPUP_MAX_ITEMS)
        popup_items[popup_count++] = (popup_item_t){ label, icon, action, arg };
}

static int popup_item_height(size_t i)
{
    return popup_items[i].label ? POPUP_ITEM_H : 9;
}

/* Lay the collected items out at (x, y), flipping upwards/leftwards so the
 * menu never leaves the screen or covers the taskbar. */
static void popup_show_menu(int x, int y)
{
    int width = 150, height = 8;
    for (size_t i = 0; i < popup_count; i++) {
        if (popup_items[i].label)
            width = MAX(width, gfx_text_width(popup_items[i].label) + 48);
        height += popup_item_height(i);
    }
    rect_t space = wm_workspace();
    if (x + width > gfx_width())
        x = MAX(0, x - width);
    if (y + height > space.h)
        y = MAX(0, y - height);
    popup_rect = rect_make(x, y, width, height);
    popup_kind = POPUP_MENU;
    popup_hot = -1;
    popup_dirty = true;
}

static rect_t popup_item_rect(size_t index)
{
    int y = popup_rect.y + 4;
    for (size_t i = 0; i < index; i++)
        y += popup_item_height(i);
    return rect_make(popup_rect.x + 3, y, popup_rect.w - 6,
                     popup_item_height(index));
}

static void open_desktop_menu(int x, int y)
{
    popup_close();
    popup_count = 0;
    popup_add("Terminal", "terminal", ACT_LAUNCH, PATH_TERMINAL);
    popup_add("Files", "folder", ACT_LAUNCH, PATH_FILES);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Task Manager", "taskmgr", ACT_LAUNCH, PATH_TASKMGR);
    popup_add("Settings", "settings", ACT_LAUNCH, PATH_SETTINGS);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Show desktop", "desktop", ACT_SHOW_DESKTOP, NULL);
    popup_add("About Ciel", "info", ACT_LAUNCH, PATH_ABOUT);
    popup_show_menu(x, y);
}

static void open_icon_menu(int x, int y, const app_entry_t *app)
{
    popup_close();
    popup_count = 0;
    popup_add("Open", app->icon_name, ACT_LAUNCH, app->path);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Task Manager", "taskmgr", ACT_LAUNCH, PATH_TASKMGR);
    popup_show_menu(x, y);
}

static void open_window_menu(int x, int y, window_t *win)
{
    popup_close();
    popup_count = 0;
    if (win->minimized)
        popup_add("Restore", "up", ACT_WIN_RESTORE, NULL);
    else
        popup_add("Minimize", "down", ACT_WIN_MINIMIZE, NULL);
    popup_add(win->maximized ? "Restore size" : "Maximize", "desktop",
              ACT_WIN_MAXIMIZE, NULL);
    popup_add(NULL, NULL, ACT_NONE, NULL);
    popup_add("Close", "close", ACT_WIN_CLOSE, NULL);
    popup_show_menu(x, y);
    popup_window = win;
}

static void open_tray_menu(int x, int y)
{
    popup_close();
    popup_count = 0;
    popup_add(audio_is_muted() ? "Unmute sound" : "Mute sound",
              audio_is_muted() ? "volume" : "volume_mute", ACT_TOGGLE_MUTE,
              NULL);
    popup_add("Settings", "settings", ACT_LAUNCH, PATH_SETTINGS);
    popup_add("Task Manager", "taskmgr", ACT_LAUNCH, PATH_TASKMGR);
    popup_show_menu(x, y);
}

static void open_calendar(void)
{
    bool was_open = popup_kind == POPUP_CALENDAR;
    popup_close();
    if (was_open)
        return;
    rect_t clock = tray_item_rect(TRAY_CLOCK);
    int w = 7 * 28 + 24, h = 7 * 20 + 70;
    popup_rect = rect_make(MIN(clock.x + clock.w, gfx_width() - 4) - w,
                           gfx_height() - TASKBAR_HEIGHT - h - 2, w, h);
    popup_kind = POPUP_CALENDAR;
    popup_dirty = true;
    taskbar_dirty = true;
}

static bool window_alive(window_t *target)
{
    for (window_t *w = wm_bottom(); w; w = w->above)
        if (w == target)
            return true;
    return false;
}

static void run_action(action_t action, const char *arg, window_t *win)
{
    switch (action) {
    case ACT_LAUNCH:
        launch_path(arg, single_instance_path(arg));
        break;
    case ACT_SHOW_DESKTOP:
        wm_show_desktop();
        break;
    case ACT_WIN_RESTORE:
        if (win)
            wm_focus(win);
        break;
    case ACT_WIN_MINIMIZE:
        if (win && !win->minimized)
            wm_toggle_minimize(win);
        break;
    case ACT_WIN_MAXIMIZE:
        if (win) {
            wm_focus(win);
            wm_toggle_maximize(win);
        }
        break;
    case ACT_WIN_CLOSE:
        if (win)
            wm_close(win);
        break;
    case ACT_TOGGLE_MUTE:
        audio_set_muted(!audio_is_muted());
        break;
    case ACT_RESTART:
        desktop_shutdown(true);
        break;
    case ACT_SHUTDOWN:
        desktop_shutdown(false);
        break;
    case ACT_NONE:
        break;
    }
    taskbar_dirty = true;
}

static void popup_activate(int index)
{
    if (popup_kind != POPUP_MENU || index < 0 || index >= (int)popup_count ||
        !popup_items[index].label)
        return;
    popup_item_t item = popup_items[index];
    window_t *win = popup_window && window_alive(popup_window) ? popup_window
                                                               : NULL;
    popup_close();
    run_action(item.action, item.arg, win);
}

static void popup_move(int delta)
{
    if (!popup_count)
        return;
    int index = popup_hot;
    for (size_t guard = 0; guard < popup_count; guard++) {
        index = (index + delta + (int)popup_count) % (int)popup_count;
        if (popup_items[index].label)
            break;
    }
    popup_hot = index;
    popup_dirty = true;
}

/* Sakamoto's day-of-week, 0 = Sunday. */
static int weekday(int y, int m, int d)
{
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    if (m < 3)
        y -= 1;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

static int days_in_month(int y, int m)
{
    static const int days[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return m == 2 && leap ? 29 : days[m - 1];
}

static void draw_calendar(rect_t r)
{
    static const char *const months[] = {
        "January", "February", "March", "April", "May", "June", "July",
        "August", "September", "October", "November", "December",
    };
    static const char *const days[] = {
        "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday",
        "Saturday",
    };
    widget_panel(r, COLOR_PANEL_LIGHT, COLOR_BORDER);
    gfx_gradient_v(r.x + 2, r.y + 2, r.w - 4, 40, COLOR_TITLE_ACTIVE,
                   COLOR_ACCENT_DARK);
    widget_icon(r.x + 8, r.y + 6, 32, ICON_CALENDAR);
    rtc_time_t now;
    rtc_read(&now);
    char line[48];
    if (!now.valid || now.month < 1 || now.month > 12) {
        gfx_text(r.x + 48, r.y + 14, "Clock unavailable", COLOR_PANEL_LIGHT);
        return;
    }
    int wd = weekday(now.year, now.month, now.day);
    gfx_text(r.x + 48, r.y + 5, days[wd], RGB(0xf2, 0xf4, 0xf7));
    ksnprintf(line, sizeof(line), "%u %s %u", now.day, months[now.month - 1],
              now.year);
    gfx_text(r.x + 48, r.y + 22, line, RGB(0xc8, 0xcf, 0xe6));

    int gx = r.x + 12, gy = r.y + 50;
    static const char *const heads[] = { "Su", "Mo", "Tu", "We", "Th", "Fr",
                                         "Sa" };
    for (int i = 0; i < 7; i++)
        gfx_text(gx + i * 28 + 6, gy, heads[i],
                 i == 0 || i == 6 ? COLOR_DANGER : COLOR_TEXT_DIM);
    gfx_hline(gx, gy + 18, 7 * 28, COLOR_BORDER);
    int first = weekday(now.year, now.month, 1);
    int count = days_in_month(now.year, now.month);
    for (int d = 1; d <= count; d++) {
        int cell = first + d - 1;
        int cx = gx + (cell % 7) * 28, cy = gy + 22 + (cell / 7) * 20;
        ksnprintf(line, sizeof(line), "%2d", d);
        if (d == now.day) {
            gfx_fill_rect(cx + 2, cy - 1, 24, 18, COLOR_ACCENT_DARK);
            gfx_text(cx + 6, cy, line, RGB(0xff, 0xff, 0xff));
        } else {
            gfx_text(cx + 6, cy, line, COLOR_TEXT);
        }
    }
    uint32_t s = (uint32_t)(timer_ticks() / 1000);
    ksnprintf(line, sizeof(line), "%02u:%02u:%02u  up %uh %02um", now.hour,
              now.minute, now.second, s / 3600, (s / 60) % 60);
    gfx_text(r.x + 12, r.y + r.h - 20, line, COLOR_TEXT_DIM);
}

static void draw_popup(void)
{
    if (popup_kind == POPUP_NONE)
        return;
    rect_t r = popup_rect;
    gfx_clip_reset();
    gfx_clip_push(r);
    if (popup_kind == POPUP_CALENDAR) {
        draw_calendar(r);
    } else {
        widget_panel(r, RGB(0xf8, 0xfa, 0xfe), RGB(0x4c, 0x6b, 0x9e));
        for (size_t i = 0; i < popup_count; i++) {
            rect_t item = popup_item_rect(i);
            if (!popup_items[i].label) {
                gfx_hline(item.x + 4, item.y + 4, item.w - 8,
                          RGB(0xc4, 0xd2, 0xe4));
                continue;
            }
            bool hot = (int)i == popup_hot;
            if (hot) {
                gfx_gradient_v(item.x, item.y, item.w, item.h,
                               RGB(0x55, 0x85, 0xdb), RGB(0x3a, 0x67, 0xbe));
                gfx_rect(item.x, item.y, item.w, item.h, RGB(0x2f, 0x55, 0xa0));
            }
            if (popup_items[i].icon)
                widget_icon_name(item.x + 6, item.y + (item.h - 16) / 2, 16,
                                 popup_items[i].icon);
            gfx_text(item.x + 30, item.y + (item.h - FONT_H) / 2,
                     popup_items[i].label,
                     hot ? RGB(0xff, 0xff, 0xff) : COLOR_TEXT);
        }
    }
    gfx_clip_pop();
    popup_dirty = false;
}

/* Tooltips */

enum {
    HOVER_NONE  = 0,
    HOVER_TRAY  = 1,    /* + tray_item_t */
    HOVER_QUICK = 50,   /* + quick launch index */
    HOVER_TASK  = 100,  /* + task button index */
    HOVER_ICON  = 200,  /* + desktop icon index */
};

static int hover_target_at(int x, int y)
{
    if (menu_open || popup_kind != POPUP_NONE)
        return HOVER_NONE;
    if (rect_contains(taskbar_rect(), x, y)) {
        for (int i = 0; i < TRAY_COUNT; i++)
            if (rect_contains(tray_item_rect((tray_item_t)i), x, y))
                return HOVER_TRAY + i;
        for (size_t i = 0; i < QUICK_COUNT; i++)
            if (rect_contains(quick_button_rect(i), x, y))
                return HOVER_QUICK + (int)i;
        size_t index = 0;
        for (window_t *w = wm_bottom(); w; w = w->above, index++)
            if (rect_contains(task_button_rect(index), x, y))
                return HOVER_TASK + (int)index;
        return HOVER_NONE;
    }
    rect_t space = wm_workspace();
    for (window_t *w = wm_top(); w; w = w->below)
        if (!w->minimized && rect_contains(w->frame, x, y))
            return HOVER_NONE;
    int icon = rect_contains(space, x, y) ? desktop_icon_at(x, y) : -1;
    return icon >= 0 ? HOVER_ICON + icon : HOVER_NONE;
}

static bool tooltip_build(int target)
{
    if (target >= HOVER_ICON) {
        size_t i = (size_t)(target - HOVER_ICON);
        if (i >= desktop_icon_count)
            return false;
        const app_entry_t *app = desktop_icons[i];
        ksnprintf(tooltip_text, sizeof(tooltip_text), "%s",
                  app->summary && app->summary[0] ? app->summary : app->name);
        return true;
    }
    if (target >= HOVER_TASK) {
        size_t index = 0;
        for (window_t *w = wm_bottom(); w; w = w->above, index++)
            if ((int)index == target - HOVER_TASK) {
                strlcpy(tooltip_text, w->title, sizeof(tooltip_text));
                return true;
            }
        return false;
    }
    if (target >= HOVER_QUICK) {
        size_t i = (size_t)(target - HOVER_QUICK);
        if (i >= QUICK_COUNT)
            return false;
        strlcpy(tooltip_text, quick_items[i].label, sizeof(tooltip_text));
        return true;
    }
    switch (target - HOVER_TRAY) {
    case TRAY_NETWORK:
        if (!net_available()) {
            strlcpy(tooltip_text, "No network adapter", sizeof(tooltip_text));
        } else if (!net_config()->configured) {
            strlcpy(tooltip_text, "Network: not connected",
                    sizeof(tooltip_text));
        } else {
            char address[20];
            net_format_address(net_config()->address, address, sizeof(address));
            ksnprintf(tooltip_text, sizeof(tooltip_text), "Network: %s",
                      address);
        }
        return true;
    case TRAY_VOLUME:
        if (!audio_available())
            strlcpy(tooltip_text, "No sound device", sizeof(tooltip_text));
        else
            ksnprintf(tooltip_text, sizeof(tooltip_text),
                      "Volume %u%%%s (wheel adjusts, click mutes)",
                      audio_get_volume(), audio_is_muted() ? ", muted" : "");
        return true;
    case TRAY_MEMORY: {
        uint32_t used, total;
        memory_usage(&used, &total);
        ksnprintf(tooltip_text, sizeof(tooltip_text),
                  "Memory: %u of %u KiB in use", used, total);
        return true;
    }
    case TRAY_CLOCK: {
        rtc_time_t now;
        rtc_read(&now);
        if (now.valid)
            ksnprintf(tooltip_text, sizeof(tooltip_text),
                      "%04u-%02u-%02u %02u:%02u:%02u", now.year, now.month,
                      now.day, now.hour, now.minute, now.second);
        else
            strlcpy(tooltip_text, "Uptime", sizeof(tooltip_text));
        return true;
    }
    default:
        return false;
    }
}

/* Hiding also disarms the hover timer: a tooltip only comes back after the
 * pointer moves onto something again. */
static void tooltip_hide(void)
{
    hover_target = HOVER_NONE;
    if (!tooltip_visible)
        return;
    tooltip_visible = false;
    wm_expose_rect(tooltip_rect);
}

static void tooltip_show(int target, int mx, int my)
{
    if (!tooltip_build(target))
        return;
    int w = gfx_text_width(tooltip_text) + 12, h = FONT_H + 6;
    int x = CLAMP(mx - w / 2, 2, gfx_width() - w - 2);
    int y = target < HOVER_ICON ? gfx_height() - TASKBAR_HEIGHT - h - 4
                                : my + 22;
    tooltip_rect = rect_make(x, y, w, h);
    tooltip_visible = true;
    wm_expose_rect(tooltip_rect);
}

static void draw_tooltip(void)
{
    if (!tooltip_visible)
        return;
    gfx_clip_reset();
    rect_t r = tooltip_rect;
    gfx_fill_rect(r.x, r.y, r.w, r.h, RGB(0xff, 0xf8, 0xd8));
    gfx_rect(r.x, r.y, r.w, r.h, COLOR_TEXT_DARK);
    gfx_text(r.x + 6, r.y + 3, tooltip_text, COLOR_TEXT_DARK);
}

static void track_hover(int x, int y)
{
    int target = hover_target_at(x, y);
    if (target == hover_target)
        return;
    tooltip_hide();
    hover_target = target;
    hover_since = timer_ticks();
}

/* Shutdown */

NORETURN void desktop_shutdown(bool reboot)
{
    const char *message = reboot ? "Restarting Ciel ..."
                                 : "Ciel has been shut down.";
    gfx_clip_reset();
    gfx_clear(RGB(0x14, 0x35, 0x7c));
    widget_icon_name(gfx_width() / 2 - 24, gfx_height() / 2 - 90, 48,
                     "ciel_white");
    gfx_text(gfx_width() / 2 - gfx_text_width(message) / 2, gfx_height() / 2,
             message, RGB(0xf2, 0xf6, 0xff));
    if (!reboot) {
        const char *hint = "It is now safe to close the QEMU window.";
        gfx_text(gfx_width() / 2 - gfx_text_width(hint) / 2,
                 gfx_height() / 2 + 24, hint, RGB(0xb8, 0xd0, 0xf0));
    }
    gfx_mark_all_dirty();
    gfx_present();

    klog("[boot] %s\n", message);
    timer_sleep(900);

    if (reboot)
        arch_reboot();
    arch_shutdown();
}

/* Input handling */

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

/* System shortcuts that work no matter which window has focus. */
static bool handle_shortcut(const key_event_t *ev)
{
    bool super = ev->mods & KMOD_SUPER;
    bool ctrl_alt = (ev->mods & (KMOD_CTRL | KMOD_ALT)) ==
                    (KMOD_CTRL | KMOD_ALT);
    int key = lower(ev->code);

    if ((ev->mods & KMOD_CTRL) && (ev->mods & KMOD_SHIFT) &&
        ev->code == KEY_ESCAPE) {
        launch_path(PATH_TASKMGR, true);
        return true;
    }
    if ((super || ctrl_alt) && key == 'd') {
        popup_close();
        wm_show_desktop();
        taskbar_dirty = true;
        return true;
    }
    if ((super && key == 'e') || (ctrl_alt && key == 'f')) {
        launch_path(PATH_FILES, false);
        return true;
    }
    if ((super && key == 't') || (ctrl_alt && key == 't')) {
        launch_path(PATH_TERMINAL, false);
        return true;
    }
    if (super && key == 'i') {
        launch_path(PATH_SETTINGS, true);
        return true;
    }
    if (super && (ev->code == KEY_LEFT || ev->code == KEY_RIGHT)) {
        wm_snap(wm_focused(), ev->code == KEY_LEFT ? -1 : 1);
        return true;
    }
    if (super && ev->code == KEY_UP) {
        wm_maximize(wm_focused());
        return true;
    }
    if (super && ev->code == KEY_DOWN) {
        window_t *w = wm_focused();
        if (w && w->maximized)
            wm_toggle_maximize(w);
        else if (w)
            wm_toggle_minimize(w);
        taskbar_dirty = true;
        return true;
    }
    return false;
}

static bool handle_global_key(const key_event_t *ev)
{
    tooltip_hide();

    if (popup_kind == POPUP_MENU) {
        switch (ev->code) {
        case KEY_ESCAPE:
            popup_close();
            return true;
        case KEY_UP:
            popup_move(-1);
            return true;
        case KEY_DOWN:
            popup_move(1);
            return true;
        case KEY_ENTER:
            popup_activate(popup_hot);
            return true;
        default:
            break;
        }
    } else if (popup_kind == POPUP_CALENDAR && ev->code == KEY_ESCAPE) {
        popup_close();
        return true;
    }

    /* Start menu navigation swallows keys while it is open. */
    if (menu_open) {
        switch (ev->code) {
        case KEY_ESCAPE:
            menu_toggle();
            return true;
        case KEY_UP:
            if (menu_app_index >= 0)
                menu_move_app(-1);
            else
                menu_move(-1);
            return true;
        case KEY_DOWN:
            if (menu_app_index >= 0)
                menu_move_app(1);
            else
                menu_move(1);
            return true;
        case KEY_ENTER:
            if (menu_app_index >= 0 &&
                menu_rows[menu_index].kind == ROW_CATEGORY) {
                size_t app_count = 0;
                const app_entry_t *apps = apps_registry(&app_count);
                size_t app_i = cat_app_at(menu_rows[menu_index].cat,
                                          (size_t)menu_app_index);
                if (app_i != SIZE_MAX)
                    menu_close_and_launch(&apps[app_i]);
            } else {
                menu_activate((size_t)menu_index);
            }
            return true;
        case KEY_RIGHT:
            if (menu_index >= 0 && menu_index < (int)menu_row_count &&
                menu_rows[menu_index].kind == ROW_CATEGORY)
                menu_app_index = menu_app_count(menu_rows[menu_index].cat) ? 0 : -1;
            menu_dirty = true;
            return true;
        case KEY_LEFT:
            menu_app_index = -1;
            menu_dirty = true;
            return true;
        default:
            break;
        }
    }

    if (handle_shortcut(ev))
        return true;
    if ((ev->mods & KMOD_CTRL) && ev->code == KEY_ESCAPE) {
        menu_toggle();
        return true;
    }
    if (ev->code == KEY_SUPER) {
        menu_toggle();
        return true;
    }
    if (ev->code == KEY_F12) {
        menu_toggle();
        return true;
    }
    if ((ev->mods & KMOD_ALT) && ev->code == KEY_TAB) {
        wm_cycle_focus();
        taskbar_dirty = true;
        return true;
    }
    if ((ev->mods & KMOD_ALT) && ev->code == KEY_F4) {
        window_t *focused = wm_focused();
        if (focused)
            wm_close(focused);
        taskbar_dirty = true;
        return true;
    }
    /* With no window focused, Enter opens the selected desktop icon. */
    if (!wm_focused() && desktop_selected >= 0 && ev->code == KEY_ENTER) {
        launch_program(desktop_icons[desktop_selected]);
        return true;
    }
    return false;
}

static void handle_tray_click(const mouse_event_t *ev, tray_item_t item)
{
    if (ev->wheel && item == TRAY_VOLUME && audio_available()) {
        int volume = CLAMP((int)audio_get_volume() + ev->wheel * 5, 0, 100);
        audio_set_volume((uint8_t)volume);
        if (audio_is_muted() && ev->wheel > 0)
            audio_set_muted(false);
        tooltip_hide();
        hover_target = HOVER_TRAY + TRAY_VOLUME;
        hover_since = timer_ticks() - TOOLTIP_DELAY;
        taskbar_dirty = true;
        return;
    }
    if (ev->pressed & MOUSE_RIGHT) {
        open_tray_menu(ev->x, taskbar_rect().y - 1);
        return;
    }
    if (!(ev->pressed & MOUSE_LEFT))
        return;
    switch (item) {
    case TRAY_NETWORK:
        launch_path(PATH_SETTINGS, true);
        break;
    case TRAY_VOLUME:
        if (audio_available())
            audio_set_muted(!audio_is_muted());
        else
            desktop_notify("No sound device found");
        break;
    case TRAY_MEMORY:
        launch_path(PATH_TASKMGR, true);
        break;
    case TRAY_CLOCK:
        open_calendar();
        break;
    default:
        break;
    }
    taskbar_dirty = true;
}

static bool handle_taskbar_click(const mouse_event_t *ev)
{
    for (int i = 0; i < TRAY_COUNT; i++)
        if (rect_contains(tray_item_rect((tray_item_t)i), ev->x, ev->y)) {
            handle_tray_click(ev, (tray_item_t)i);
            return true;
        }
    if (!ev->pressed)
        return true;

    if (rect_contains(start_button_rect(), ev->x, ev->y)) {
        if (ev->pressed & MOUSE_LEFT)
            menu_toggle();
        return true;
    }

    for (size_t i = 0; i < QUICK_COUNT; i++) {
        if (rect_contains(quick_button_rect(i), ev->x, ev->y)) {
            if (ev->pressed & MOUSE_LEFT)
                launch_path(quick_items[i].path, false);
            return true;
        }
    }

    size_t index = 0;
    for (window_t *w = wm_bottom(); w; w = w->above, index++) {
        rect_t r = task_button_rect(index);
        if (!task_button_visible(r) || !rect_contains(r, ev->x, ev->y))
            continue;
        if (ev->pressed & MOUSE_RIGHT) {
            open_window_menu(ev->x, taskbar_rect().y - 1, w);
        } else if (ev->pressed & MOUSE_MIDDLE) {
            wm_close(w);
        } else if (ev->pressed & MOUSE_LEFT) {
            if (w == wm_focused() && !w->minimized)
                wm_toggle_minimize(w);
            else
                wm_focus(w);
        }
        taskbar_dirty = true;
        return true;
    }
    if (ev->pressed & MOUSE_RIGHT)
        open_desktop_menu(ev->x, taskbar_rect().y - 1);
    return true;
}

static void handle_desktop_click(const mouse_event_t *ev)
{
    if (!ev->pressed)
        return;
    int icon = desktop_icon_at(ev->x, ev->y);
    desktop_select(icon);
    if (ev->pressed & MOUSE_RIGHT) {
        if (icon >= 0)
            open_icon_menu(ev->x, ev->y, desktop_icons[icon]);
        else
            open_desktop_menu(ev->x, ev->y);
        return;
    }
    if (!(ev->pressed & MOUSE_LEFT))
        return;
    uint64_t now = timer_ticks();
    if (icon >= 0 && icon == desktop_last_click &&
        now - desktop_last_click_time < DOUBLE_CLICK_MS) {
        desktop_last_click = -1;
        launch_program(desktop_icons[icon]);
        return;
    }
    desktop_last_click = icon;
    desktop_last_click_time = now;
}

/* Returns true when an open popup consumed the event. */
static bool handle_popup_mouse(const mouse_event_t *ev)
{
    if (popup_kind == POPUP_NONE)
        return false;
    if (rect_contains(popup_rect, ev->x, ev->y)) {
        if (popup_kind == POPUP_MENU) {
            int hot = -1;
            for (size_t i = 0; i < popup_count; i++)
                if (popup_items[i].label &&
                    rect_contains(popup_item_rect(i), ev->x, ev->y))
                    hot = (int)i;
            if (hot != popup_hot) {
                popup_hot = hot;
                popup_dirty = true;
            }
            if (ev->released & (MOUSE_LEFT | MOUSE_RIGHT) && hot >= 0)
                popup_activate(hot);
        }
        return true;
    }
    if (ev->pressed) {
        /* A click elsewhere dismisses the popup; a click on the clock
         * must not immediately reopen the calendar it just closed. */
        bool on_clock = popup_kind == POPUP_CALENDAR &&
                        rect_contains(tray_item_rect(TRAY_CLOCK), ev->x, ev->y);
        popup_close();
        return on_clock;
    }
    return false;
}

static void handle_mouse_event(const mouse_event_t *ev)
{
    if (ev->moved)
        track_hover(ev->x, ev->y);
    if (ev->pressed)
        tooltip_hide();

    if (handle_popup_mouse(ev))
        return;

    if (menu_open) {
        rect_t r = menu_rect();
        if (rect_contains(r, ev->x, ev->y)) {
            if (ev->x >= r.x + MENU_WIDTH) {
                for (size_t n = 0;; n++) {
                    size_t app_i = cat_app_at(menu_rows[menu_index].cat, n);
                    if (app_i == SIZE_MAX)
                        break;
                    if (!rect_contains(menu_app_rect(n), ev->x, ev->y))
                        continue;
                    if ((int)n != menu_app_index) {
                        menu_app_index = (int)n;
                        menu_dirty = true;
                    }
                    if (ev->pressed & MOUSE_LEFT) {
                        size_t app_count = 0;
                        const app_entry_t *apps = apps_registry(&app_count);
                        menu_close_and_launch(&apps[app_i]);
                    }
                    return;
                }
                return;
            }
            for (size_t i = 0; i < menu_row_count; i++) {
                if (menu_rows[i].kind == ROW_SEPARATOR)
                    continue;
                if (rect_contains(menu_item_rect(i), ev->x, ev->y)) {
                    if ((int)i != menu_index) {
                        menu_index = (int)i;
                        menu_app_index = -1;
                        menu_dirty = true;
                    }
                    if ((ev->pressed & MOUSE_LEFT) &&
                        menu_rows[i].kind != ROW_CATEGORY)
                        menu_activate(i);
                    return;
                }
            }
            return;
        }
        if (ev->pressed) {
            /* A click outside an open menu just dismisses it; clicking the
             * Start button is the toggle itself. */
            menu_toggle();
            if (rect_contains(start_button_rect(), ev->x, ev->y))
                return;
        }
    }

    if (rect_contains(taskbar_rect(), ev->x, ev->y)) {
        handle_taskbar_click(ev);
        return;
    }

    if (!wm_handle_mouse(ev))
        handle_desktop_click(ev);
    else if (ev->pressed)
        desktop_select(-1);
}

/* Compositing */

static bool rects_overlap(rect_t a, rect_t b)
{
    return !rect_empty(rect_intersect(a, b));
}

static rect_t rect_union_local(rect_t a, rect_t b)
{
    int x0 = MIN(a.x, b.x), y0 = MIN(a.y, b.y);
    int x1 = MAX(a.x + a.w, b.x + b.w);
    int y1 = MAX(a.y + a.h, b.y + b.h);
    return rect_make(x0, y0, x1 - x0, y1 - y0);
}

/* Overlays sit above the windows; anything repainted underneath them has to
 * be covered again. */
static void touch_overlays(rect_t area)
{
    if (rects_overlap(taskbar_rect(), area))
        taskbar_dirty = true;
    if (menu_open && rects_overlap(menu_frame_rect(), area))
        menu_dirty = true;
    if (popup_kind != POPUP_NONE && rects_overlap(popup_rect, area))
        popup_dirty = true;
}

static void draw_overlays(void)
{
    if (taskbar_dirty)
        draw_taskbar();
    if (menu_open && menu_dirty)
        draw_menu();
    if (popup_dirty)
        draw_popup();
    draw_notification();
    draw_tooltip();
}

static void composite(bool full)
{
    if (full) {
        gfx_clip_reset();
        draw_wallpaper();
        for (window_t *w = wm_bottom(); w; w = w->above)
            wm_draw_window(w);
        taskbar_dirty = menu_dirty = true;
        popup_dirty = popup_kind != POPUP_NONE;
        draw_overlays();
        return;
    }

    /* Render invalidated windows independently, then compose every cached
     * surface bottom-to-top.  A lower window can never paint over a higher
     * one just because it happened to be invalidated later. */
    rect_t exposed[16];
    size_t nexposed = wm_take_exposed(exposed, ARRAY_SIZE(exposed));
    rect_t repaint = rect_make(0, 0, 0, 0);
    for (size_t i = 0; i < nexposed; i++) {
        repaint = rect_empty(repaint) ? exposed[i] : rect_union_local(repaint, exposed[i]);
        touch_overlays(exposed[i]);
    }
    for (window_t *w = wm_bottom(); w; w = w->above)
        if (!w->minimized && w->needs_redraw)
            repaint = rect_empty(repaint) ? w->frame : rect_union_local(repaint, w->frame);

    if (!rect_empty(repaint)) {
        gfx_clip_push(repaint);
        draw_wallpaper();
        gfx_clip_pop();
        for (window_t *w = wm_bottom(); w; w = w->above) {
            if (w->minimized || !rects_overlap(w->frame, repaint))
                continue;
            if (w->needs_redraw || !wm_window_cached(w))
                wm_draw_window(w);
            gfx_clip_push(repaint);
            wm_blit_window(w);
            gfx_clip_pop();
            touch_overlays(w->frame);
        }
    }
    draw_overlays();
}

/* Display state shared by successive kernel loop ticks. */
static uint64_t last_frame;
static bool pending_full;
static size_t last_window_count;
static window_t *last_focused;

void desktop_start(void)
{
    wm_init();
    desktop_user_window_init();
    apps_discover();
    build_menu();
    build_desktop_icons();
    mouse_set_bounds(gfx_width(), gfx_height());

    klog("[desk] desktop starting (%dx%d, %u menu categories, %u icons)\n",
         gfx_width(), gfx_height(), (uint32_t)menu_cat_count,
         (uint32_t)desktop_icon_count);

    composite(true);
    int mx, my;
    mouse_get_position(&mx, &my);
    cursor_save_and_draw(mx, my);
    gfx_present();
    cursor_restore();

    last_frame = 0;
    pending_full = false;
}

bool desktop_step(void *context)
{
    UNUSED(context);
    bool dirty = false;
    int mx, my;

    /* Keyboard */
    key_event_t key;
    while (keyboard_poll(&key)) {
        if (handle_global_key(&key))
            dirty = true;
        else if (wm_handle_key(&key))
            dirty = true;
    }

    /* Mouse */
    mouse_event_t mouse;
    bool moved = false;
    while (mouse_poll(&mouse)) {
        handle_mouse_event(&mouse);
        moved = true;
    }

    /* Application ticks */
    for (window_t *w = wm_bottom(); w; w = w->above)
        if (w->cls->on_tick && w->cls->on_tick(w)) {
            wm_invalidate(w);
            dirty = true;
        }

    /* Window list changes (apps opening/closing windows on their own)
     * must reach the taskbar buttons. */
    if (wm_count() != last_window_count || wm_focused() != last_focused) {
        last_window_count = wm_count();
        last_focused = wm_focused();
        taskbar_dirty = true;
    }

    /* Clock and tray status, once a second. */
    uint32_t second = (uint32_t)(timer_ticks() / 1000);
    if (second != last_clock_second) {
        last_clock_second = second;
        taskbar_dirty     = true;
        if (popup_kind == POPUP_CALENDAR)
            popup_dirty = true;
        dirty             = true;
    }

    /* Tooltip after the pointer rests on something for a moment. */
    if (hover_target && !tooltip_visible &&
        timer_ticks() - hover_since > TOOLTIP_DELAY) {
        mouse_get_position(&mx, &my);
        tooltip_show(hover_target, mx, my);
        dirty = true;
    }

    /* Notification expiry */
    if (notification[0] && timer_ticks() > notification_until) {
        notification[0] = '\0';
        wm_expose_rect(notification_rect);
        dirty = true;
    }

    /* A full repaint may be requested in a frame we end up skipping, so
     * the request has to survive until we actually draw. */
    pending_full |= wm_take_full_redraw();
    if (wm_any_dirty() || taskbar_dirty || menu_dirty || popup_dirty)
        dirty = true;

    uint64_t now = timer_ticks();
    if ((dirty || moved) && now - last_frame >= 15) {
        last_frame = now;

        /* Repair the area the cursor covered in the previous frame. */
        if (!rect_empty(cursor_rect))
            gfx_mark_dirty(cursor_rect.x, cursor_rect.y, cursor_rect.w,
                           cursor_rect.h);
        if (dirty || pending_full) {
            composite(pending_full);
            pending_full = false;
        }

        mouse_get_position(&mx, &my);
        cursor_save_and_draw(mx, my);
        gfx_present();
        cursor_restore();
    }

    return false;
}
