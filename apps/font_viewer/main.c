#include <ciel/api.h>
#include <ciel/file_dialog.h>
#include <ciel/msgbox.h>
#include <ciel/widgets.h>
#include <font.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    CMD_OPEN = 1, CMD_REFRESH, CMD_EXIT,
    CMD_INSTALL_USER, CMD_INSTALL_SYS, CMD_SET_MONO, CMD_RESET_MONO, CMD_UNINSTALL,
    CMD_VIEW_WATERFALL, CMD_VIEW_GLYPHS,
    CMD_FILTER_ALL, CMD_FILTER_SYS, CMD_FILTER_USER,
    CMD_HELP
};

enum {
    FILTER_ALL = 0, FILTER_SYSTEM = 1, FILTER_USER = 2,
    VIEW_WATERFALL = 0, VIEW_GLYPHS = 1,
    MAX_FONTS = 64,
    SIDEBAR_W = 216,
    BAR_H = CIEL_MENU_HEIGHT,
    FOOT_H = 24
};

#define ITEM(label, id) {label, id, false, false}
static ciel_menu_item_t file_menu[] = {
    ITEM("Open font file...   Ctrl+O", CMD_OPEN),
    ITEM("Refresh library         F5", CMD_REFRESH),
    ITEM("Exit                Ctrl+Q", CMD_EXIT)
};
static ciel_menu_item_t font_menu[] = {
    ITEM("Install for current user", CMD_INSTALL_USER),
    ITEM("Install system-wide", CMD_INSTALL_SYS),
    ITEM("Use as monospace font", CMD_SET_MONO),
    ITEM("Reset monospace default", CMD_RESET_MONO),
    ITEM("Uninstall font...", CMD_UNINSTALL)
};
static ciel_menu_item_t view_menu[] = {
    ITEM("Waterfall preview", CMD_VIEW_WATERFALL),
    ITEM("Character map", CMD_VIEW_GLYPHS),
    ITEM("Show all fonts", CMD_FILTER_ALL),
    ITEM("System fonts only", CMD_FILTER_SYS),
    ITEM("User & global installed", CMD_FILTER_USER)
};
static ciel_menu_item_t help_menu[] = {
    ITEM("Font Manager help", CMD_HELP)
};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", file_menu),
    CIEL_MENU("Font", font_menu),
    CIEL_MENU("View", view_menu),
    CIEL_MENU("Help", help_menu)
};

static ciel_widget_view_t ui;
static ciel_file_portal_t picker;
static ciel_font_info_t library[MAX_FONTS];
static unsigned library_count;
static int visible_idx[MAX_FONTS + 1]; /* -1 = external file */
static unsigned visible_count;

static bool has_external, closing;
static ciel_font_info_t external_info;
static ciel_font_info_t external_match;
static int external_installed_scope;

static int selected_vis;
static int list_scroll;
static unsigned scope_filter = FILTER_ALL;
static unsigned view_mode = VIEW_WATERFALL;
static uint32_t selected_glyph = 'A';

static char active_mono[CIEL_PATH_MAX];
static char sample_text[128] = "The quick brown fox jumps over the lazy dog 0123456789";
static ciel_input_edit_t sample_edit;
static bool sample_focused;
static char status_msg[128];

/* Active preview renderer state (one font open at a time for low RAM). */
static int ttf_fd = -1;
static truetype_t ttf_face;
static font_t ttf_font;
static glyph_cache_t ttf_cache[128];
static bool ttf_ready;

static uint8_t *psf_buf;
static size_t psf_bytes;
static glyph_map_t *psf_map;
static font_t psf_font;
static bool psf_ready;

static int scope_tab_edges[4], mode_tab_edges[3];
static int scope_tab_y, mode_tab_y;
static ciel_box_t btn_install_user, btn_install_sys, btn_uninstall;
static ciel_box_t btn_use_mono, btn_reset_mono, btn_open;
static ciel_box_t sample_box, list_box, glyph_grid_box;

static bool in_box(ciel_box_t b, int x, int y)
{
    return b.width > 0 && b.height > 0 &&
           x >= b.x && x < b.x + b.width &&
           y >= b.y && y < b.y + b.height;
}

static const ciel_font_info_t *current_font(void)
{
    if (!visible_count || selected_vis < 0 || (unsigned)selected_vis >= visible_count)
        return NULL;
    int idx = visible_idx[selected_vis];
    if (idx < 0)
        return has_external ? &external_info : NULL;
    return &library[idx];
}

static void unload_preview(void)
{
    if (ttf_fd >= 0) {
        ciel_close(ttf_fd);
        ttf_fd = -1;
    }
    ttf_ready = false;
    free(psf_buf);
    psf_buf = NULL;
    psf_bytes = 0;
    free(psf_map);
    psf_map = NULL;
    psf_ready = false;
}

static void load_preview_for_current(void)
{
    unload_preview();
    const ciel_font_info_t *f = current_font();
    if (!f || !f->supported)
        return;
    if (f->format == CIEL_FONT_FMT_TTF) {
        ttf_fd = ciel_open(f->path);
        if (ttf_fd >= 0) {
            if (font_truetype(&ttf_font, &ttf_face, ttf_fd, ttf_cache, 128) == 0) {
                ttf_ready = true;
            } else {
                ciel_close(ttf_fd);
                ttf_fd = -1;
            }
        }
    } else if (f->format == CIEL_FONT_FMT_PSF2) {
        int fd = ciel_open(f->path);
        if (fd < 0)
            return;
        uint64_t sz = 0;
        if (ciel_file_size(fd, &sz) == 0 && sz >= 32 && sz <= 65536) {
            psf_buf = malloc((size_t)sz);
            if (psf_buf) {
                size_t got = 0;
                while (got < (size_t)sz) {
                    int n = ciel_read(fd, psf_buf + got, (unsigned)(sz - got));
                    if (n <= 0)
                        break;
                    got += (size_t)n;
                }
                if (got == (size_t)sz) {
                    psf_bytes = got;
                    psf_map = calloc(1024, sizeof(glyph_map_t));
                    if (font_psf2(&psf_font, psf_buf, psf_bytes, psf_map, psf_map ? 1024 : 0) == 0)
                        psf_ready = true;
                }
            }
        }
        ciel_close(fd);
    }
}

static void update_title(void)
{
}

static void sync_menus(void)
{
    const ciel_font_info_t *f = current_font();
    bool can_install_sys = f && (f->scope == CIEL_FONT_SCOPE_EXTERNAL ||
                                 f->scope == CIEL_FONT_SCOPE_USER);
    bool can_uninstall = f && (f->scope == CIEL_FONT_SCOPE_GLOBAL ||
                               f->scope == CIEL_FONT_SCOPE_USER ||
                               (f->scope == CIEL_FONT_SCOPE_EXTERNAL &&
                                (external_installed_scope == CIEL_FONT_SCOPE_GLOBAL ||
                                 external_installed_scope == CIEL_FONT_SCOPE_USER)));
    font_menu[0].disabled = !f || f->scope == CIEL_FONT_SCOPE_USER || f->scope == CIEL_FONT_SCOPE_SYSTEM;
    font_menu[1].disabled = !can_install_sys;
    font_menu[2].disabled = !f || f->format != CIEL_FONT_FMT_TTF || !f->supported;
    font_menu[3].disabled = !active_mono[0];
    font_menu[4].disabled = !can_uninstall;
    view_menu[0].checked = (view_mode == VIEW_WATERFALL);
    view_menu[1].checked = (view_mode == VIEW_GLYPHS);
    view_menu[2].checked = (scope_filter == FILTER_ALL);
    view_menu[3].checked = (scope_filter == FILTER_SYSTEM);
    view_menu[4].checked = (scope_filter == FILTER_USER);
}

static void rebuild_visible(const char *prefer_path)
{
    visible_count = 0;
    if (has_external)
        visible_idx[visible_count++] = -1;
    for (unsigned i = 0; i < library_count; i++) {
        unsigned s = library[i].scope;
        if (scope_filter == FILTER_SYSTEM && s != CIEL_FONT_SCOPE_SYSTEM)
            continue;
        if (scope_filter == FILTER_USER && s == CIEL_FONT_SCOPE_SYSTEM)
            continue;
        visible_idx[visible_count++] = (int)i;
    }
    int found = -1;
    if (prefer_path && *prefer_path) {
        for (unsigned i = 0; i < visible_count; i++) {
            int idx = visible_idx[i];
            const char *p = idx < 0 ? external_info.path : library[idx].path;
            if (!strcmp(p, prefer_path)) {
                found = (int)i;
                break;
            }
        }
    }
    if (found >= 0)
        selected_vis = found;
    else if (selected_vis >= (int)visible_count)
        selected_vis = visible_count ? (int)visible_count - 1 : 0;
    if (list_scroll > selected_vis)
        list_scroll = selected_vis;
    load_preview_for_current();
    update_title();
    sync_menus();
    ui.dirty = true;
}

static void refresh_library(const char *prefer_path)
{
    library_count = ciel_font_scan(library, MAX_FONTS);
    if (ciel_font_get_mono(active_mono, sizeof(active_mono)) != 0)
        active_mono[0] = 0;
    if (has_external) {
        if (ciel_font_probe(external_info.path, &external_info) != 0)
            has_external = false;
        else
            external_installed_scope = ciel_font_check_installed(external_info.path, &external_match);
    }
    rebuild_visible(prefer_path);
}

static void open_font_file(const char *path)
{
    ciel_font_info_t info;
    if (ciel_font_probe(path, &info) != 0) {
        ciel_msgbox("Cannot Open Font",
                    "This file is not a valid or supported font.\n"
                    "Supported formats: TrueType (.ttf), OpenType (.otf) and PSF2 (.psf).",
                    CIEL_MB_OK, CIEL_MB_ICON_WARNING);
        return;
    }
    if (info.scope == CIEL_FONT_SCOPE_EXTERNAL) {
        external_info = info;
        has_external = true;
        external_installed_scope = ciel_font_check_installed(path, &external_match);
        refresh_library(path);
        if (external_installed_scope == CIEL_FONT_SCOPE_SYSTEM)
            snprintf(status_msg, sizeof(status_msg), "Opened file (already built-in system font)");
        else if (external_installed_scope == CIEL_FONT_SCOPE_GLOBAL)
            snprintf(status_msg, sizeof(status_msg), "Opened file (already installed system-wide)");
        else if (external_installed_scope == CIEL_FONT_SCOPE_USER)
            snprintf(status_msg, sizeof(status_msg), "Opened file (already installed for current user)");
        else
            snprintf(status_msg, sizeof(status_msg), "Opened external font (not installed)");
    } else {
        has_external = false;
        scope_filter = FILTER_ALL;
        refresh_library(path);
        snprintf(status_msg, sizeof(status_msg), "Viewing installed font: %s", info.full_name);
    }
}

static void do_install(bool system_wide)
{
    const ciel_font_info_t *f = current_font();
    if (!f)
        return;
    char installed[CIEL_PATH_MAX];
    int r = ciel_font_install(f->path, system_wide ? 1 : 0, installed, sizeof(installed));
    if (r != 0) {
        ciel_msgbox("Install Failed",
                    system_wide
                        ? "Could not install font system-wide (/data/fonts).\nCheck administrator permissions or disk space."
                        : "Could not install font for current user (~/.fonts).",
                    CIEL_MB_OK, CIEL_MB_ICON_CRITICAL);
        return;
    }
    char name[96];
    snprintf(name, sizeof(name), "%s", f->full_name);
    has_external = false;
    scope_filter = FILTER_ALL;
    refresh_library(installed);
    snprintf(status_msg, sizeof(status_msg), "Installed %s (%s)",
             name, system_wide ? "system-wide" : "current user");
    ciel_msgbox("Font Installed",
                system_wide
                    ? "The font has been installed system-wide in /data/fonts."
                    : "The font has been installed for your user in ~/.fonts.",
                CIEL_MB_OK, CIEL_MB_ICON_SUCCESS);
}

static void do_uninstall(void)
{
    const ciel_font_info_t *f = current_font();
    if (!f)
        return;
    const char *target = f->path;
    unsigned target_scope = f->scope;
    char name[96];
    snprintf(name, sizeof(name), "%s", f->full_name);

    if (f->scope == CIEL_FONT_SCOPE_EXTERNAL) {
        if (external_installed_scope == CIEL_FONT_SCOPE_GLOBAL ||
            external_installed_scope == CIEL_FONT_SCOPE_USER) {
            target = external_match.path;
            target_scope = (unsigned)external_installed_scope;
        } else {
            return;
        }
    }
    if (target_scope == CIEL_FONT_SCOPE_SYSTEM) {
        ciel_msgbox("Protected System Font",
                    "Built-in fonts in /system/fonts cannot be uninstalled.",
                    CIEL_MB_OK, CIEL_MB_ICON_INFO);
        return;
    }
    char prompt[256];
    snprintf(prompt, sizeof(prompt),
             "Uninstall \"%s\"?\nLocation: %s", name, target);
    if (ciel_msgbox("Uninstall Font", prompt,
                    CIEL_MB_YES | CIEL_MB_NO, CIEL_MB_ICON_WARNING) != CIEL_MB_YES)
        return;

    if (ciel_font_uninstall(target) != 0) {
        ciel_msgbox("Uninstall Failed",
                    "Could not remove the font file. Check permissions.",
                    CIEL_MB_OK, CIEL_MB_ICON_CRITICAL);
        return;
    }
    refresh_library(NULL);
    snprintf(status_msg, sizeof(status_msg), "Uninstalled %s", name);
}

static void do_set_mono(void)
{
    const ciel_font_info_t *f = current_font();
    if (!f)
        return;
    if (f->format != CIEL_FONT_FMT_TTF || !f->supported) {
        ciel_msgbox("Unsupported Role",
                    "Only supported TrueType (.ttf) fonts can be selected as the Terminal/Code monospace font.",
                    CIEL_MB_OK, CIEL_MB_ICON_INFO);
        return;
    }
    if (ciel_font_set_mono(f->path) != 0) {
        ciel_msgbox("Save Failed",
                    "Could not save font configuration to ~/.config/fonts.conf.",
                    CIEL_MB_OK, CIEL_MB_ICON_CRITICAL);
        return;
    }
    snprintf(active_mono, sizeof(active_mono), "%s", f->path);
    snprintf(status_msg, sizeof(status_msg), "Set %s as monospace font (applies to new apps)", f->full_name);
    sync_menus();
    ui.dirty = true;
}

static void do_reset_mono(void)
{
    ciel_font_set_mono("");
    active_mono[0] = 0;
    snprintf(status_msg, sizeof(status_msg), "Reset monospace font to built-in Ciel AA Mono");
    sync_menus();
    ui.dirty = true;
}

static void start_open_picker(void)
{
    char dir[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_FONTS, NULL, dir, sizeof(dir)) != 0)
        snprintf(dir, sizeof(dir), "/");
    ciel_portal_open(&picker, CIEL_FILE_OPEN, dir, "ttf,otf,psf,psfu", NULL);
}

static void draw_psf_scaled(ciel_canvas_t *c, int x, int y, int scale,
                            const char *text, uint32_t color, int max_w)
{
    if (!psf_ready || !text)
        return;
    int cx = x;
    for (const unsigned char *p = (const unsigned char *)text; *p; p++) {
        if (max_w > 0 && cx - x + 8 * scale > max_w)
            break;
        const uint8_t *rows = font_glyph(&psf_font, *p);
        for (int gy = 0; gy < 16; gy++) {
            uint8_t bits = rows[gy];
            for (int gx = 0; gx < 8; gx++) {
                if (bits & (128 >> gx))
                    ciel_canvas_fill(c, cx + gx * scale, y + gy * scale, scale, scale, color);
            }
        }
        cx += 8 * scale;
    }
}

static const char *scope_label(unsigned scope)
{
    switch (scope) {
    case CIEL_FONT_SCOPE_SYSTEM: return "Built-in System";
    case CIEL_FONT_SCOPE_GLOBAL: return "Installed System-wide";
    case CIEL_FONT_SCOPE_USER:   return "Installed for User";
    default:                     return "External File";
    }
}

static const char *scope_tag(unsigned scope)
{
    switch (scope) {
    case CIEL_FONT_SCOPE_SYSTEM: return "SYS";
    case CIEL_FONT_SCOPE_GLOBAL: return "GLB";
    case CIEL_FONT_SCOPE_USER:   return "USR";
    default:                     return "NEW";
    }
}

static const char *format_label(unsigned fmt)
{
    switch (fmt) {
    case CIEL_FONT_FMT_TTF:  return "TrueType (.ttf)";
    case CIEL_FONT_FMT_OTF:  return "OpenType CFF (.otf)";
    case CIEL_FONT_FMT_PSF2: return "PSF2 Bitmap (.psf)";
    default:                 return "Unknown";
    }
}

static font_surface_t canvas_surface(const ciel_canvas_t *c)
{
    return (font_surface_t){
        .pixels = c->tile,
        .stride = c->width,
        .tx = c->tx,
        .ty = c->ty,
        .width = c->width,
        .height = c->height,
        .surface_width = c->surface_width
    };
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *c, void *context)
{
    (void)context;
    const ciel_gui_theme_t *t = &view->theme;
    int W = (int)view->width, H = (int)view->height;
    ciel_canvas_fill(c, 0, 0, W, H, t->panel);

    int body_y = BAR_H;
    int body_h = H - BAR_H - FOOT_H;
    ciel_canvas_fill(c, 0, body_y, SIDEBAR_W, body_h, t->panel);
    ciel_canvas_fill(c, SIDEBAR_W, body_y, 1, body_h, t->border);

    /* Native scope filter tabs connected to the font list panel */
    static const char *const tabs[3] = {"All", "System", "User"};
    scope_tab_y = body_y + 6;
    int tab_h = 24;
    int tw = (SIDEBAR_W - 16) / 3;
    scope_tab_edges[0] = 8;
    scope_tab_edges[1] = 8 + tw;
    scope_tab_edges[2] = 8 + tw * 2;
    scope_tab_edges[3] = SIDEBAR_W - 8;

    /* Font list panel sits directly below the native tabs */
    list_box = (ciel_box_t){8, scope_tab_y + tab_h - 1, SIDEBAR_W - 16, body_h - (tab_h + 13)};
    ciel_canvas_fill(c, list_box.x, list_box.y, list_box.width, list_box.height, t->surface);
    ciel_canvas_frame(c, list_box.x, list_box.y, list_box.width, list_box.height, t->border);
    ciel_canvas_tabs(c, scope_tab_edges, scope_tab_y, tab_h, tabs, 3, (int)scope_filter);
    ciel_canvas_fill(c, scope_tab_edges[scope_filter] + 1, list_box.y,
                     scope_tab_edges[scope_filter + 1] - scope_tab_edges[scope_filter] - 2, 3, t->surface);

    int row_h = 26;
    int max_rows = (list_box.height - 4) / row_h;
    if (max_rows < 1)
        max_rows = 1;
    if (selected_vis < list_scroll)
        list_scroll = selected_vis;
    if (selected_vis >= list_scroll + max_rows)
        list_scroll = selected_vis - max_rows + 1;
    if (list_scroll < 0)
        list_scroll = 0;

    for (int row = 0; row < max_rows; row++) {
        int vi = list_scroll + row;
        if ((unsigned)vi >= visible_count)
            break;
        int idx = visible_idx[vi];
        const ciel_font_info_t *item = idx < 0 ? &external_info : &library[idx];
        int ry = list_box.y + 2 + row * row_h;
        bool sel = (vi == selected_vis);
        uint32_t fg = sel ? t->accent_text : t->foreground;
        uint32_t sub = sel ? t->accent_text : t->muted;
        if (sel)
            ciel_canvas_fill(c, list_box.x + 2, ry, list_box.width - 4, row_h - 1, t->selection);
        else if (row & 1)
            ciel_canvas_fill(c, list_box.x + 2, ry, list_box.width - 4, row_h - 1, t->panel);

        bool is_active_mono = active_mono[0] && !strcmp(active_mono, item->path);
        const char *tag = is_active_mono ? "MONO" : scope_tag(item->scope);
        int tag_w = is_active_mono ? 40 : 28;
        ciel_canvas_text(c, list_box.x + 8, ry + 5, list_box.width - tag_w - 16,
                         item->full_name, fg);
        ciel_canvas_text(c, list_box.x + list_box.width - tag_w - 4, ry + 5, tag_w,
                         tag, is_active_mono && !sel ? t->accent : sub);
    }

    if (!visible_count)
        ciel_canvas_text(c, list_box.x + 12, list_box.y + 12, list_box.width - 24,
                         "No fonts in this filter.", t->muted);

    /* Right panel */
    int rx = SIDEBAR_W + 12;
    int rw = W - rx - 12;
    const ciel_font_info_t *f = current_font();

    btn_install_user = btn_install_sys = btn_uninstall = (ciel_box_t){0};
    btn_use_mono = btn_reset_mono = btn_open = (ciel_box_t){0};
    sample_box = glyph_grid_box = (ciel_box_t){0};
    mode_tab_y = -1;

    if (f) {
        int hy = body_y + 8;
        int hh = 88;
        ciel_canvas_fill(c, rx, hy, rw, hh, t->surface);
        ciel_canvas_frame(c, rx, hy, rw, hh, t->border);

        font_surface_t surf = canvas_surface(c);
        if (ttf_ready) {
            font_ttf_draw(&ttf_face, &surf, rx + 10, hy + 8, rw - 20, 26,
                          f->full_name, t->foreground);
        } else {
            const font_t *old = c->font;
            c->font = font_ui_bold();
            ciel_canvas_text(c, rx + 10, hy + 10, rw - 20, f->full_name, t->foreground);
            c->font = old;
        }

        char sub[192];
        const char *inst_str = scope_label(f->scope);
        if (f->scope == CIEL_FONT_SCOPE_EXTERNAL) {
            if (external_installed_scope == CIEL_FONT_SCOPE_SYSTEM)
                inst_str = "Already installed (Built-in System)";
            else if (external_installed_scope == CIEL_FONT_SCOPE_GLOBAL)
                inst_str = "Already installed (System-wide)";
            else if (external_installed_scope == CIEL_FONT_SCOPE_USER)
                inst_str = "Already installed (Current User)";
            else
                inst_str = "Not installed";
        }
        snprintf(sub, sizeof(sub), "%s  |  %u glyphs  |  %u KB  |  %s",
                 format_label(f->format), f->glyphs, (f->size_bytes + 1023u) / 1024u, inst_str);
        ciel_canvas_text(c, rx + 10, hy + 38, rw - 20, sub, t->muted);

        int bx = rx + 10, by = hy + 59;
        bool not_installed = (f->scope == CIEL_FONT_SCOPE_EXTERNAL &&
                              external_installed_scope == CIEL_FONT_SCOPE_EXTERNAL);
        bool can_install_user = not_installed ||
                                (f->scope == CIEL_FONT_SCOPE_EXTERNAL &&
                                 external_installed_scope != CIEL_FONT_SCOPE_USER &&
                                 external_installed_scope != CIEL_FONT_SCOPE_SYSTEM);
        bool can_install_sys = not_installed || f->scope == CIEL_FONT_SCOPE_USER ||
                               (f->scope == CIEL_FONT_SCOPE_EXTERNAL &&
                                external_installed_scope == CIEL_FONT_SCOPE_USER);
        bool can_uninstall = (f->scope == CIEL_FONT_SCOPE_GLOBAL ||
                              f->scope == CIEL_FONT_SCOPE_USER ||
                              (f->scope == CIEL_FONT_SCOPE_EXTERNAL &&
                               (external_installed_scope == CIEL_FONT_SCOPE_GLOBAL ||
                                external_installed_scope == CIEL_FONT_SCOPE_USER)));

        if (can_install_user) {
            btn_install_user = (ciel_box_t){bx, by, 102, 22};
            ciel_canvas_button(c, bx, by, 102, 22, "Install (User)", true);
            bx += 108;
        }
        if (can_install_sys) {
            btn_install_sys = (ciel_box_t){bx, by, 114, 22};
            ciel_canvas_button(c, bx, by, 114, 22, "Install (System)", !can_install_user);
            bx += 120;
        }
        if (can_uninstall) {
            btn_uninstall = (ciel_box_t){bx, by, 76, 22};
            ciel_canvas_button(c, bx, by, 76, 22, "Uninstall", false);
            bx += 82;
        }
        if (f->format == CIEL_FONT_FMT_TTF && f->supported && bx + 104 < rx + rw - 82) {
            bool is_mono = active_mono[0] && !strcmp(active_mono, f->path);
            btn_use_mono = (ciel_box_t){bx, by, 104, 22};
            ciel_canvas_button(c, bx, by, 104, 22,
                               is_mono ? "Active Mono" : "Set Mono Font", is_mono);
            bx += 110;
            if (is_mono && bx + 60 < rx + rw - 78) {
                btn_reset_mono = (ciel_box_t){bx, by, 58, 22};
                ciel_canvas_button(c, bx, by, 58, 22, "Reset", false);
            }
        }

        btn_open = (ciel_box_t){rx + rw - 78, by, 68, 22};
        ciel_canvas_button(c, btn_open.x, btn_open.y, btn_open.width, btn_open.height,
                           "Open...", false);

        /* Native preview mode tabs (Waterfall / Glyphs) */
        static const char *const mode_tabs[2] = {"Waterfall", "Glyphs"};
        mode_tab_y = hy + hh + 8;
        int mtab_h = 24;
        mode_tab_edges[0] = rx + 4;
        mode_tab_edges[1] = rx + 104;
        mode_tab_edges[2] = rx + 196;

        /* Preview area framed right under the tabs */
        int py = mode_tab_y + mtab_h - 1;
        int meta_h = 42;
        int ph = H - FOOT_H - py - meta_h - 8;
        if (ph < 80)
            ph = 80;
        ciel_canvas_fill(c, rx, py, rw, ph, t->surface);
        ciel_canvas_frame(c, rx, py, rw, ph, t->border);
        ciel_canvas_tabs(c, mode_tab_edges, mode_tab_y, mtab_h, mode_tabs, 2, (int)view_mode);
        ciel_canvas_fill(c, mode_tab_edges[view_mode] + 1, py,
                         mode_tab_edges[view_mode + 1] - mode_tab_edges[view_mode] - 2, 3, t->surface);

        if (!f->supported) {
            const font_t *old = c->font;
            c->font = font_ui_bold();
            ciel_canvas_text(c, rx + 14, py + 18, rw - 28,
                             "Outline preview not available for this format", t->foreground);
            c->font = old;
            ciel_canvas_text(c, rx + 14, py + 40, rw - 28,
                             "Metadata was loaded and you can still install or manage this font file.",
                             t->muted);
            ciel_canvas_text(c, rx + 14, py + 60, rw - 28,
                             "Full anti-aliased preview supports TrueType (.ttf) and PSF2 (.psf) fonts.",
                             t->muted);
        } else if (view_mode == VIEW_WATERFALL) {
            sample_box = (ciel_box_t){rx + 10, py + 8, rw - 20, 22};
            ciel_canvas_input(c, sample_box, sample_text, &sample_edit, sample_focused);

            int wy = py + 38;
            int max_y = py + ph - 8;
            if (ttf_ready) {
                static const unsigned sizes[] = {12, 16, 22, 30, 38};
                for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
                    unsigned sz = sizes[i];
                    if (wy + (int)sz > max_y)
                        break;
                    char lbl[12];
                    snprintf(lbl, sizeof(lbl), "%upx", sz);
                    ciel_canvas_text(c, rx + 10, wy + (int)sz / 2 - 7, 32, lbl, t->muted);
                    font_ttf_draw(&ttf_face, &surf, rx + 46, wy, rw - 58, sz,
                                  sample_text[0] ? sample_text : "AaBbCcDdEeFfGg 0123456789",
                                  t->foreground);
                    wy += (int)sz + 10;
                    if (wy < max_y - 4)
                        ciel_canvas_fill(c, rx + 10, wy - 5, rw - 20, 1, t->panel);
                }
                if (wy + 20 <= max_y) {
                    ciel_canvas_text(c, rx + 10, wy + 2, 32, "ABC", t->muted);
                    font_ttf_draw(&ttf_face, &surf, rx + 46, wy, rw - 58, 16,
                                  "ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz 0123456789 !@#$%&*()",
                                  t->foreground);
                }
            } else if (psf_ready) {
                static const int scales[] = {1, 2, 3};
                for (unsigned i = 0; i < 3; i++) {
                    int sc = scales[i];
                    if (wy + 16 * sc > max_y)
                        break;
                    char lbl[12];
                    snprintf(lbl, sizeof(lbl), "%dx", sc);
                    ciel_canvas_text(c, rx + 10, wy + 8 * sc - 7, 32, lbl, t->muted);
                    draw_psf_scaled(c, rx + 46, wy, sc,
                                    sample_text[0] ? sample_text : "AaBbCcDdEe 0123456789",
                                    t->foreground, rw - 58);
                    wy += 16 * sc + 12;
                }
            }
        } else {
            glyph_grid_box = (ciel_box_t){rx + 10, py + 10, rw - 130, ph - 20};
            int cell = 28;
            int cols = glyph_grid_box.width / cell;
            if (cols < 1)
                cols = 1;
            int rows = glyph_grid_box.height / cell;
            for (int i = 0; i < 94; i++) {
                int r = i / cols, col = i % cols;
                if (r >= rows)
                    break;
                uint32_t ch = (uint32_t)(33 + i);
                int cx = glyph_grid_box.x + col * cell;
                int cy = glyph_grid_box.y + r * cell;
                if (cx + cell <= c->tx || cx >= c->tx + c->width ||
                    cy + cell <= c->ty || cy >= c->ty + c->height)
                    continue;
                bool sel = (ch == selected_glyph);
                if (sel)
                    ciel_canvas_fill(c, cx + 1, cy + 1, cell - 2, cell - 2, t->selection);
                else
                    ciel_canvas_frame(c, cx, cy, cell, cell, t->panel);
                uint32_t colr = sel ? t->accent_text : t->foreground;
                if (ttf_ready) {
                    font_ttf_draw_glyph(&ttf_face, &surf, cx + 8, cy + 5, 18, ch, colr);
                } else if (psf_ready) {
                    char s[2] = {(char)ch, 0};
                    draw_psf_scaled(c, cx + 10, cy + 6, 1, s, colr, cell);
                }
            }

            int ix = glyph_grid_box.x + glyph_grid_box.width + 10;
            int iw = rx + rw - ix - 10;
            if (iw >= 80 && ix < c->tx + c->width && ix + iw > c->tx &&
                py + 10 < c->ty + c->height && py + 124 > c->ty) {
                ciel_canvas_fill(c, ix, py + 10, iw, 114, t->panel);
                ciel_canvas_frame(c, ix, py + 10, iw, 114, t->border);
                if (ttf_ready) {
                    font_ttf_draw_glyph(&ttf_face, &surf, ix + iw / 2 - 14, py + 22, 44,
                                        selected_glyph, t->foreground);
                } else if (psf_ready) {
                    char s[2] = {(char)selected_glyph, 0};
                    draw_psf_scaled(c, ix + iw / 2 - 12, py + 24, 3, s, t->foreground, iw - 8);
                }
                char uinfo[32];
                snprintf(uinfo, sizeof(uinfo), "U+%04X '%c'",
                         selected_glyph, (selected_glyph >= 32 && selected_glyph < 127) ? (char)selected_glyph : '?');
                ciel_canvas_text(c, ix + 8, py + 94, iw - 16, uinfo, t->foreground);
            }
        }

        /* Metadata footer panel */
        int my = py + ph + 6;
        ciel_canvas_fill(c, rx, my, rw, meta_h - 4, t->panel);
        ciel_canvas_frame(c, rx, my, rw, meta_h - 4, t->border);
        char m1[192], m2[192];
        snprintf(m1, sizeof(m1), "Family: %s  |  Style: %s  |  %s  |  Version: %s",
                 f->family, f->style, f->is_mono ? "Monospace" : "Proportional",
                 f->version[0] ? f->version : "n/a");
        snprintf(m2, sizeof(m2), "Path: %s", f->path);
        ciel_canvas_text(c, rx + 8, my + 4, rw - 16, m1, t->foreground);
        ciel_canvas_text(c, rx + 8, my + 20, rw - 16, m2, t->muted);
    }

    /* Status bar */
    ciel_canvas_fill(c, 0, H - FOOT_H, W, FOOT_H, t->panel);
    ciel_canvas_fill(c, 0, H - FOOT_H, W, 1, t->border);
    char foot[192];
    if (status_msg[0])
        snprintf(foot, sizeof(foot), "%s", status_msg);
    else
        snprintf(foot, sizeof(foot), "%u installed font%s  |  Monospace: %s",
                 library_count, library_count == 1 ? "" : "s",
                 active_mono[0] ? active_mono : "Built-in Ciel AA Mono");
    ciel_canvas_text(c, 10, H - FOOT_H + 5, W - 20, foot, t->muted);
}

static void on_action(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)view;
    (void)context;
    switch (id) {
    case CMD_OPEN: start_open_picker(); break;
    case CMD_REFRESH:
        status_msg[0] = 0;
        refresh_library(current_font() ? current_font()->path : NULL);
        break;
    case CMD_EXIT: closing = true; break;
    case CMD_INSTALL_USER: do_install(false); break;
    case CMD_INSTALL_SYS: do_install(true); break;
    case CMD_SET_MONO: do_set_mono(); break;
    case CMD_RESET_MONO: do_reset_mono(); break;
    case CMD_UNINSTALL: do_uninstall(); break;
    case CMD_VIEW_WATERFALL: view_mode = VIEW_WATERFALL; sync_menus(); ui.dirty = true; break;
    case CMD_VIEW_GLYPHS: view_mode = VIEW_GLYPHS; sync_menus(); ui.dirty = true; break;
    case CMD_FILTER_ALL: scope_filter = FILTER_ALL; rebuild_visible(NULL); break;
    case CMD_FILTER_SYS: scope_filter = FILTER_SYSTEM; rebuild_visible(NULL); break;
    case CMD_FILTER_USER: scope_filter = FILTER_USER; rebuild_visible(NULL); break;
    case CMD_HELP:
        ciel_msgbox("Font Manager Help",
                    "Browse installed fonts in /system/fonts (built-in),\n"
                    "/data/fonts (system-wide) and ~/.fonts (current user).\n\n"
                    "Open any .ttf, .otf or .psf file to inspect its glyphs,\n"
                    "check whether it is installed, install it locally or\n"
                    "system-wide, or assign a TrueType font as your monospace\n"
                    "font for Terminal and code editors.",
                    CIEL_MB_OK, CIEL_MB_ICON_INFO);
        break;
    }
}

int main(int argc, char **argv)
{
    if (ciel_widget_open(&ui, "Fonts", 760, 500) < 0)
        return 1;
    ui.on_paint = paint;
    ui.on_action = on_action;
    ciel_widget_menus(&ui, menus, 4);
    ciel_input_begin(&sample_edit, sample_text, false);

    refresh_library("/system/fonts/LiberationSans-Regular.ttf");
    if (argc > 1 && argv[1] && argv[1][0])
        open_font_file(argv[1]);

    while (!closing) {
        ciel_gui_event_t ev;
        if (ciel_widget_pump(&ui, &ev) <= 0)
            break;

        if (picker.pid) {
            int pr = ciel_portal_poll(&picker);
            if (pr > 0) {
                char chosen[CIEL_PATH_MAX];
                if (ciel_portal_result(&picker, 0, chosen, sizeof(chosen)) == 0)
                    open_font_file(chosen);
                ui.dirty = true;
            }
        }

        if (ev.type == CIEL_GUI_CLOSE)
            break;
        if (ev.type == CIEL_GUI_RESIZE || ev.type == CIEL_GUI_THEME_CHANGED) {
            ui.dirty = true;
            continue;
        }
        if (ciel_input_popup(&ui, &ev, sample_box, &sample_edit, sample_text, sizeof(sample_text))) {
            ui.dirty = true;
            continue;
        }
        if (ciel_widget_event(&ui, &ev))
            continue;

        if (sample_focused && sample_box.width > 0 &&
            ciel_input_event(&sample_edit, sample_box, sample_text, sizeof(sample_text), &ev)) {
            ui.dirty = true;
            continue;
        }

        if (ev.type == CIEL_GUI_MOUSE && (ev.code & CIEL_GUI_MOUSE_LEFT)) {
            int mx = ev.x, my = ev.y;
            sample_focused = in_box(sample_box, mx, my);
            if (sample_focused) {
                ciel_input_event(&sample_edit, sample_box, sample_text, sizeof(sample_text), &ev);
                ui.dirty = true;
                continue;
            }
            if (my >= scope_tab_y && my < scope_tab_y + 24) {
                int st = ciel_tab_at(scope_tab_edges, 3, mx);
                if (st >= 0) {
                    scope_filter = (unsigned)st;
                    rebuild_visible(NULL);
                    goto next_ev;
                }
            }
            if (mode_tab_y >= 0 && my >= mode_tab_y && my < mode_tab_y + 24) {
                int mt = ciel_tab_at(mode_tab_edges, 2, mx);
                if (mt >= 0) {
                    view_mode = (unsigned)mt;
                    sync_menus();
                    ui.dirty = true;
                    goto next_ev;
                }
            }
            if (in_box(list_box, mx, my)) {
                int row = (my - list_box.y - 2) / 26;
                int vi = list_scroll + row;
                if (row >= 0 && (unsigned)vi < visible_count && vi != selected_vis) {
                    selected_vis = vi;
                    status_msg[0] = 0;
                    load_preview_for_current();
                    update_title();
                    sync_menus();
                    ui.dirty = true;
                }
                goto next_ev;
            }
            if (in_box(btn_install_user, mx, my)) { do_install(false); goto next_ev; }
            if (in_box(btn_install_sys, mx, my))  { do_install(true);  goto next_ev; }
            if (in_box(btn_uninstall, mx, my))    { do_uninstall();    goto next_ev; }
            if (in_box(btn_use_mono, mx, my))     { do_set_mono();     goto next_ev; }
            if (in_box(btn_reset_mono, mx, my))   { do_reset_mono();   goto next_ev; }
            if (in_box(btn_open, mx, my))         { start_open_picker(); goto next_ev; }
            if (view_mode == VIEW_GLYPHS && in_box(glyph_grid_box, mx, my)) {
                int cell = 28;
                int cols = glyph_grid_box.width / cell;
                if (cols < 1) cols = 1;
                int col = (mx - glyph_grid_box.x) / cell;
                int row = (my - glyph_grid_box.y) / cell;
                int idx = row * cols + col;
                if (idx >= 0 && idx < 94) {
                    selected_glyph = (uint32_t)(33 + idx);
                    ui.dirty = true;
                }
            }
            ui.dirty = true;
        } else if (ev.type == CIEL_GUI_MOUSE && (int32_t)ev.ch != 0 && visible_count) {
            if (in_box(list_box, ev.x, ev.y)) {
                int next = selected_vis + ((int32_t)ev.ch > 0 ? -1 : 1);
                if (next < 0) next = 0;
                if (next >= (int)visible_count) next = (int)visible_count - 1;
                if (next != selected_vis) {
                    selected_vis = next;
                    load_preview_for_current();
                    update_title();
                    sync_menus();
                    ui.dirty = true;
                }
            }
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.mods & CIEL_MOD_CTRL) {
                if (ev.code == 'o' || ev.code == 'O') { start_open_picker(); continue; }
                if (ev.code == 'q' || ev.code == 'Q') { break; }
            }
            if (ev.code == CIEL_KEY_F5) {
                refresh_library(current_font() ? current_font()->path : NULL);
                continue;
            }
            if (sample_focused && (ev.code == CIEL_KEY_ESCAPE || ev.code == '\n' || ev.code == '\r')) {
                sample_focused = false;
                ui.dirty = true;
                continue;
            }
            if (!sample_focused) {
                if (ev.code == CIEL_KEY_UP && selected_vis > 0) {
                    selected_vis--;
                    load_preview_for_current();
                    update_title();
                    sync_menus();
                    ui.dirty = true;
                } else if (ev.code == CIEL_KEY_DOWN && (unsigned)(selected_vis + 1) < visible_count) {
                    selected_vis++;
                    load_preview_for_current();
                    update_title();
                    sync_menus();
                    ui.dirty = true;
                }
            }
        }
    next_ev:;
    }

    unload_preview();
    ciel_portal_cancel(&picker);
    ciel_widget_close(&ui);
    return 0;
}
