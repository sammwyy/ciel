#include "taskbar.h"
#include <ciel/string.h>

static ciel_taskbar_layout_t tb, saved_tb;
static int selected_slot;

static const struct { const char *label; unsigned bit; } tray_inds[] = {
    {"Network", CIEL_HIDE_NETWORK}, {"Volume", CIEL_HIDE_VOLUME},
    {"Keyboard layout", CIEL_HIDE_LAYOUT}, {"Memory", CIEL_HIDE_MEMORY},
    {"Removable drives", CIEL_HIDE_DRIVES}, {"Clock", CIEL_HIDE_CLOCK},
    {"Application icons", CIEL_HIDE_TRAY_APPS}, {"Battery", CIEL_HIDE_BATTERY}
};

static const char *item_name(uint8_t kind)
{
    switch (kind) {
    case CIEL_TB_ITEM_START:      return "Start button";
    case CIEL_TB_ITEM_PINNED:     return "Pinned apps";
    case CIEL_TB_ITEM_WORKSPACES: return "Workspaces";
    case CIEL_TB_ITEM_TASKS:      return "Open windows";
    case CIEL_TB_ITEM_TRAY:       return "System tray";
    case CIEL_TB_ITEM_DIVIDER:    return "Divider (|)";
    case CIEL_TB_ITEM_SPACER:     return "Spacer (gap)";
    case CIEL_TB_ITEM_SHOW_DESK:  return "Show Desktop";
    default:                      return "Item";
    }
}

static const char *item_short(uint8_t kind)
{
    switch (kind) {
    case CIEL_TB_ITEM_START:      return "Start";
    case CIEL_TB_ITEM_PINNED:     return "Pins";
    case CIEL_TB_ITEM_WORKSPACES: return "WS";
    case CIEL_TB_ITEM_TASKS:      return "Windows";
    case CIEL_TB_ITEM_TRAY:       return "Tray";
    case CIEL_TB_ITEM_DIVIDER:    return "|";
    case CIEL_TB_ITEM_SPACER:     return " ";
    case CIEL_TB_ITEM_SHOW_DESK:  return "Desk";
    default:                      return "?";
    }
}

static const char *zone_tag(uint8_t zone)
{
    return zone == CIEL_TB_ZONE_CENTER ? "C" : zone == CIEL_TB_ZONE_RIGHT ? "R" : "L";
}

static bool has_item(uint8_t kind)
{
    for (uint32_t i = 0; i < tb.count; i++)
        if (tb.items[i].kind == kind)
            return true;
    return false;
}

static void apply_preset(int which, int *ux_val)
{
    memset(tb.items, 0, sizeof(tb.items));
    if (which == 0) {
        /* Classic */
        static const ciel_tb_slot_t p[] = {
            {CIEL_TB_ITEM_START,      CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_PINNED,     CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_DIVIDER,    CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_WORKSPACES, CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_DIVIDER,    CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_TASKS,      CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_TRAY,       CIEL_TB_ZONE_RIGHT},
        };
        tb.count = sizeof(p) / sizeof(p[0]);
        memcpy(tb.items, p, sizeof(p));
        tb.flags &= ~(CIEL_TB_FLAG_HIDE_WORKSPACES | CIEL_TB_FLAG_HIDE_START_TEXT);
        *ux_val &= ~CIEL_UX_TASKBAR_ICONS_ONLY;
    } else if (which == 1) {
        /* Centered Dock */
        static const ciel_tb_slot_t p[] = {
            {CIEL_TB_ITEM_START,      CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_WORKSPACES, CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_PINNED,     CIEL_TB_ZONE_CENTER},
            {CIEL_TB_ITEM_DIVIDER,    CIEL_TB_ZONE_CENTER},
            {CIEL_TB_ITEM_TASKS,      CIEL_TB_ZONE_CENTER},
            {CIEL_TB_ITEM_TRAY,       CIEL_TB_ZONE_RIGHT},
            {CIEL_TB_ITEM_SHOW_DESK,  CIEL_TB_ZONE_RIGHT},
        };
        tb.count = sizeof(p) / sizeof(p[0]);
        memcpy(tb.items, p, sizeof(p));
        tb.flags &= ~CIEL_TB_FLAG_HIDE_WORKSPACES;
        *ux_val |= CIEL_UX_TASKBAR_ICONS_ONLY;
    } else {
        /* Minimal */
        static const ciel_tb_slot_t p[] = {
            {CIEL_TB_ITEM_START,      CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_SPACER,     CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_TASKS,      CIEL_TB_ZONE_LEFT},
            {CIEL_TB_ITEM_TRAY,       CIEL_TB_ZONE_RIGHT},
            {CIEL_TB_ITEM_SHOW_DESK,  CIEL_TB_ZONE_RIGHT},
        };
        tb.count = sizeof(p) / sizeof(p[0]);
        memcpy(tb.items, p, sizeof(p));
        tb.flags |= CIEL_TB_FLAG_HIDE_WORKSPACES | CIEL_TB_FLAG_HIDE_START_TEXT;
        *ux_val |= CIEL_UX_TASKBAR_ICONS_ONLY;
    }
    selected_slot = 0;
}

void taskbar_settings_load(void)
{
    memset(&tb, 0, sizeof(tb));
    if (ciel_ioctl(0, CIEL_IOCTL_TASKBAR_GET, (uintptr_t)&tb) < 0 || !tb.count) {
        int dummy = 0;
        apply_preset(0, &dummy);
    }
    saved_tb = tb;
    selected_slot = 0;
}

bool taskbar_settings_changed(void)
{
    if (tb.flags != saved_tb.flags || tb.count != saved_tb.count)
        return true;
    for (uint32_t i = 0; i < tb.count; i++)
        if (tb.items[i].kind != saved_tb.items[i].kind ||
            tb.items[i].zone != saved_tb.items[i].zone)
            return true;
    return false;
}

int taskbar_settings_apply(void)
{
    if (!taskbar_settings_changed())
        return 0;
    int r = ciel_ioctl(0, CIEL_IOCTL_TASKBAR_SET, (uintptr_t)&tb);
    if (!r)
        saved_tb = tb;
    return r;
}

static void draw_preview_bar(ciel_canvas_t *c, int x, int y, int w, int h)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_gradient(c, x, y, w, h, t->panel_light, t->panel);
    ciel_canvas_frame(c, x, y, w, h, t->border);

    int zone_w[3] = {0, 0, 0};
    for (uint32_t i = 0; i < tb.count; i++) {
        uint8_t k = tb.items[i].kind;
        uint8_t z = tb.items[i].zone < 3 ? tb.items[i].zone : 0;
        if (k == CIEL_TB_ITEM_WORKSPACES && (tb.flags & CIEL_TB_FLAG_HIDE_WORKSPACES))
            continue;
        int pw = k == CIEL_TB_ITEM_DIVIDER ? 6 : k == CIEL_TB_ITEM_SPACER ? 12 :
                 k == CIEL_TB_ITEM_TASKS ? 58 : (int)font_measure(c->font, item_short(k), 12) + 10;
        zone_w[z] += pw + 3;
    }

    int cur_x[3] = {
        x + 4,
        x + (w - zone_w[1]) / 2,
        x + w - 4 - zone_w[2]
    };
    if (cur_x[1] < x + 4 + zone_w[0] + 4) cur_x[1] = x + 4 + zone_w[0] + 4;
    if (cur_x[2] < cur_x[1] + zone_w[1] + 4) cur_x[2] = cur_x[1] + zone_w[1] + 4;

    for (uint32_t i = 0; i < tb.count; i++) {
        uint8_t k = tb.items[i].kind;
        uint8_t z = tb.items[i].zone < 3 ? tb.items[i].zone : 0;
        if (k == CIEL_TB_ITEM_WORKSPACES && (tb.flags & CIEL_TB_FLAG_HIDE_WORKSPACES))
            continue;
        int pw = k == CIEL_TB_ITEM_DIVIDER ? 6 : k == CIEL_TB_ITEM_SPACER ? 12 :
                 k == CIEL_TB_ITEM_TASKS ? 58 : (int)font_measure(c->font, item_short(k), 12) + 10;
        int px = cur_x[z];
        cur_x[z] += pw + 3;
        if (px + pw > x + w - 3)
            continue;
        bool sel = ((int)i == selected_slot);
        if (k == CIEL_TB_ITEM_DIVIDER) {
            ciel_canvas_fill(c, px + 2, y + 5, 1, h - 10, sel ? t->accent : t->border);
            ciel_canvas_fill(c, px + 3, y + 5, 1, h - 10, t->panel_light);
        } else if (k == CIEL_TB_ITEM_SPACER) {
            if (sel)
                ciel_canvas_frame(c, px, y + 4, pw, h - 8, t->accent);
        } else {
            ciel_canvas_fill(c, px, y + 4, pw, h - 8, sel ? t->accent : t->surface);
            ciel_canvas_frame(c, px, y + 4, pw, h - 8, sel ? t->accent_light : t->border);
            const char *lbl = item_short(k);
            int tw = (int)font_measure(c->font, lbl, 12);
            ciel_canvas_text(c, px + (pw - tw) / 2, y + (h - 16) / 2, pw, lbl,
                             sel ? t->accent_text : t->foreground);
        }
    }
}

void taskbar_settings_paint(ciel_canvas_t *c, int w, int h, int tab,
                            int shell_val, int ux_val)
{
    const ciel_gui_theme_t *t = c->theme;
    int x = 22, inner = w - 44;

    if (tab == 0) {
        /* General tab */
        ciel_canvas_checkbox(c, x, 50, inner, "Show workspace switcher [1][2][3][4]",
                             (tb.flags & CIEL_TB_FLAG_HIDE_WORKSPACES) == 0, false);
        ciel_canvas_checkbox(c, x, 76, inner, "Show windows from all workspaces",
                             (tb.flags & CIEL_TB_FLAG_SHOW_ALL_WS) != 0, false);
        ciel_canvas_checkbox(c, x, 102, inner, "Show icons only for open windows",
                             (ux_val & CIEL_UX_TASKBAR_ICONS_ONLY) != 0, false);
        ciel_canvas_checkbox(c, x, 128, inner, "Compact icon-only Start button",
                             (tb.flags & CIEL_TB_FLAG_HIDE_START_TEXT) != 0, false);
        ciel_canvas_checkbox(c, x, 154, inner, "Auto-hide taskbar",
                             (ux_val & CIEL_UX_TASKBAR_AUTOHIDE) != 0, false);
        ciel_canvas_checkbox(c, x, 180, inner, "Hide pinned Quick Launch apps",
                             (shell_val & CIEL_HIDE_QUICK) != 0, false);
        ciel_canvas_checkbox(c, x, 206, inner, "Show seconds in the clock",
                             (shell_val & CIEL_CLOCK_SECONDS) != 0, false);
        ciel_canvas_checkbox(c, x, 232, inner, "Use 12-hour clock (AM/PM)",
                             (ux_val & CIEL_UX_CLOCK_12H) != 0, false);

        ciel_canvas_fill(c, x, 266, inner, 1, t->border);
        ciel_canvas_fill(c, x, 267, inner, 1, t->panel_light);
        ciel_canvas_text(c, x, 278, inner, "Taskbar height", t->foreground);
        bool is_compact = (tb.flags & CIEL_TB_FLAG_COMPACT_HEIGHT) != 0;
        bool is_tall = (tb.flags & CIEL_TB_FLAG_TALL_HEIGHT) != 0;
        bool is_normal = !is_compact && !is_tall;
        ciel_canvas_button(c, x, 302, 122, 26, "Compact (26px)", is_compact);
        ciel_canvas_button(c, x + 130, 302, 122, 26, "Normal (30px)", is_normal);
        ciel_canvas_button(c, x + 260, 302, 122, 26, "Tall (36px)", is_tall);
        ciel_canvas_text(c, x, 342, inner,
                         "Use the Layout tab to move items between Left, Center and Right.", t->muted);
    } else if (tab == 1) {
        /* Layout tab */
        ciel_canvas_text(c, x, 53, 62, "Presets:", t->muted);
        ciel_canvas_button(c, x + 66, 48, 86, 24, "Classic", false);
        ciel_canvas_button(c, x + 158, 48, 96, 24, "Centered", false);
        ciel_canvas_button(c, x + 260, 48, 86, 24, "Minimal", false);

        draw_preview_bar(c, x, 80, inner, 30);

        /* Left column: ordered list of items */
        int list_w = 216, list_y = 120, list_h = h - 196;
        ciel_canvas_fill(c, x, list_y, list_w, list_h, t->surface);
        ciel_canvas_frame(c, x, list_y, list_w, list_h, t->border);
        int row_h = 20;
        for (uint32_t i = 0; i < tb.count; i++) {
            int ry = list_y + 2 + (int)i * row_h;
            if (ry + row_h > list_y + list_h - 2)
                break;
            bool sel = ((int)i == selected_slot);
            if (sel)
                ciel_canvas_selection(c, (ciel_box_t){x + 2, ry, list_w - 4, row_h});
            uint8_t z = tb.items[i].zone < 3 ? tb.items[i].zone : 0;
            /* Small zone badge [L] / [C] / [R] */
            ciel_canvas_fill(c, x + 6, ry + 2, 20, 16, sel ? t->accent : t->panel);
            ciel_canvas_frame(c, x + 6, ry + 2, 20, 16, sel ? t->accent_light : t->border);
            ciel_canvas_text(c, x + 12, ry + 2, 14, zone_tag(z),
                             sel ? t->accent_text : t->foreground);
            ciel_canvas_text(c, x + 32, ry + 2, list_w - 38, item_name(tb.items[i].kind),
                             sel ? t->accent_text : t->foreground);
        }

        /* Right column: controls */
        int rx = x + list_w + 12, rw = inner - list_w - 12;
        int bw2 = (rw - 6) / 2;
        int bw3 = (rw - 8) / 3;
        ciel_canvas_text(c, rx, list_y, rw, "Order", t->muted);
        ciel_canvas_button(c, rx, list_y + 18, bw2, 24, "Move Up", false);
        ciel_canvas_button(c, rx + bw2 + 6, list_y + 18, bw2, 24, "Move Down", false);

        uint8_t cur_z = (selected_slot >= 0 && selected_slot < (int)tb.count)
                            ? tb.items[selected_slot].zone : 0;
        ciel_canvas_text(c, rx, list_y + 50, rw, "Section", t->muted);
        ciel_canvas_button(c, rx, list_y + 68, bw3, 24, "Left", cur_z == CIEL_TB_ZONE_LEFT);
        ciel_canvas_button(c, rx + bw3 + 4, list_y + 68, bw3, 24, "Center", cur_z == CIEL_TB_ZONE_CENTER);
        ciel_canvas_button(c, rx + (bw3 + 4) * 2, list_y + 68, bw3, 24, "Right", cur_z == CIEL_TB_ZONE_RIGHT);

        ciel_canvas_text(c, rx, list_y + 102, rw, "Insert element", t->muted);
        ciel_canvas_button(c, rx, list_y + 120, bw2, 24, "+ Divider", false);
        ciel_canvas_button(c, rx + bw2 + 6, list_y + 120, bw2, 24, "+ Spacer", false);
        ciel_canvas_button(c, rx, list_y + 148, bw2, 24, "+ Desktop", false);
        ciel_canvas_button(c, rx + bw2 + 6, list_y + 148, bw2, 24, "+ Restore", false);

        ciel_canvas_button(c, rx, list_y + 184, rw, 26, "Remove selected", false);
        ciel_canvas_text(c, x, h - 68, inner,
                         "Left / Center / Right sections auto-align without overlapping.", t->muted);
    } else {
        /* Tray tab */
        ciel_canvas_text(c, x, 50, inner, "Notification area indicators", t->foreground);
        ciel_canvas_text(c, x, 70, inner, "Unchecked icons stay accessible from the overflow button.", t->muted);
        for (unsigned i = 0; i < sizeof(tray_inds) / sizeof(tray_inds[0]); i++) {
            int col = (int)(i & 1), row = (int)(i >> 1);
            ciel_canvas_checkbox(c, x + col * (inner / 2), 104 + row * 30, inner / 2 - 8,
                                 tray_inds[i].label, !(shell_val & tray_inds[i].bit), false);
        }
        ciel_canvas_fill(c, x, 240, inner, 1, t->border);
        ciel_canvas_fill(c, x, 241, inner, 1, t->panel_light);
        ciel_canvas_text(c, x, 256, inner,
                         "Tip: use the mouse wheel over Volume to adjust audio quickly.", t->muted);
    }
}

static void insert_item(uint8_t kind)
{
    if (tb.count >= CIEL_TB_MAX_ITEMS)
        return;
    /* Prevent duplicate singleton widgets except dividers and spacers. */
    if (kind != CIEL_TB_ITEM_DIVIDER && kind != CIEL_TB_ITEM_SPACER && has_item(kind))
        return;
    int pos = (selected_slot >= 0 && selected_slot < (int)tb.count) ? selected_slot + 1 : (int)tb.count;
    uint8_t zone = (selected_slot >= 0 && selected_slot < (int)tb.count)
                       ? tb.items[selected_slot].zone : CIEL_TB_ZONE_LEFT;
    for (int i = (int)tb.count; i > pos; i--)
        tb.items[i] = tb.items[i - 1];
    tb.items[pos] = (ciel_tb_slot_t){kind, zone};
    tb.count++;
    selected_slot = pos;
}

bool taskbar_settings_click(int x, int y, int w, int h, int tab,
                            int *shell_val, int *ux_val)
{
    /* x is already offset by 22 in main.c click(), w is inner width */
    if (tab == 0) {
        if (y >= 46 && y < 258) {
            int row = (y - 46) / 26;
            switch (row) {
            case 0: tb.flags ^= CIEL_TB_FLAG_HIDE_WORKSPACES; return true;
            case 1: tb.flags ^= CIEL_TB_FLAG_SHOW_ALL_WS; return true;
            case 2: *ux_val ^= CIEL_UX_TASKBAR_ICONS_ONLY; return true;
            case 3: tb.flags ^= CIEL_TB_FLAG_HIDE_START_TEXT; return true;
            case 4: *ux_val ^= CIEL_UX_TASKBAR_AUTOHIDE; return true;
            case 5: *shell_val ^= CIEL_HIDE_QUICK; return true;
            case 6: *shell_val ^= CIEL_CLOCK_SECONDS; return true;
            case 7: *ux_val ^= CIEL_UX_CLOCK_12H; return true;
            default: break;
            }
        }
        if (y >= 302 && y < 328) {
            if (x < 122) {
                tb.flags = (tb.flags & ~CIEL_TB_FLAG_TALL_HEIGHT) | CIEL_TB_FLAG_COMPACT_HEIGHT;
                return true;
            }
            if (x >= 130 && x < 252) {
                tb.flags &= ~(CIEL_TB_FLAG_COMPACT_HEIGHT | CIEL_TB_FLAG_TALL_HEIGHT);
                return true;
            }
            if (x >= 260 && x < 382) {
                tb.flags = (tb.flags & ~CIEL_TB_FLAG_COMPACT_HEIGHT) | CIEL_TB_FLAG_TALL_HEIGHT;
                return true;
            }
        }
        return false;
    }

    if (tab == 1) {
        /* Presets */
        if (y >= 48 && y < 72) {
            if (x >= 66 && x < 152) { apply_preset(0, ux_val); return true; }
            if (x >= 158 && x < 254) { apply_preset(1, ux_val); return true; }
            if (x >= 260 && x < 346) { apply_preset(2, ux_val); return true; }
        }
        int list_w = 216, list_y = 120, list_h = h - 196;
        if (x >= 0 && x < list_w && y >= list_y && y < list_y + list_h) {
            int idx = (y - list_y - 2) / 20;
            if (idx >= 0 && idx < (int)tb.count) {
                selected_slot = idx;
                return true;
            }
        }
        int rx = list_w + 12, rw = w - list_w - 12;
        if (x >= rx && x < rx + rw) {
            int lx = x - rx;
            int bw2 = (rw - 6) / 2;
            int bw3 = (rw - 8) / 3;
            /* Order */
            if (y >= list_y + 18 && y < list_y + 42) {
                if (lx < bw2 && selected_slot > 0) {
                    ciel_tb_slot_t tmp = tb.items[selected_slot - 1];
                    tb.items[selected_slot - 1] = tb.items[selected_slot];
                    tb.items[selected_slot] = tmp;
                    selected_slot--;
                    return true;
                }
                if (lx >= bw2 + 6 && selected_slot >= 0 && selected_slot + 1 < (int)tb.count) {
                    ciel_tb_slot_t tmp = tb.items[selected_slot + 1];
                    tb.items[selected_slot + 1] = tb.items[selected_slot];
                    tb.items[selected_slot] = tmp;
                    selected_slot++;
                    return true;
                }
            }
            /* Section */
            if (y >= list_y + 68 && y < list_y + 92 && selected_slot >= 0 && selected_slot < (int)tb.count) {
                if (lx < bw3) tb.items[selected_slot].zone = CIEL_TB_ZONE_LEFT;
                else if (lx >= bw3 + 4 && lx < bw3 * 2 + 4) tb.items[selected_slot].zone = CIEL_TB_ZONE_CENTER;
                else if (lx >= (bw3 + 4) * 2) tb.items[selected_slot].zone = CIEL_TB_ZONE_RIGHT;
                return true;
            }
            /* Insert */
            if (y >= list_y + 120 && y < list_y + 144) {
                if (lx < bw2) insert_item(CIEL_TB_ITEM_DIVIDER);
                else if (lx >= bw2 + 6) insert_item(CIEL_TB_ITEM_SPACER);
                return true;
            }
            if (y >= list_y + 148 && y < list_y + 172) {
                if (lx < bw2) {
                    insert_item(CIEL_TB_ITEM_SHOW_DESK);
                } else if (lx >= bw2 + 6) {
                    if (!has_item(CIEL_TB_ITEM_WORKSPACES)) {
                        tb.flags &= ~CIEL_TB_FLAG_HIDE_WORKSPACES;
                        insert_item(CIEL_TB_ITEM_WORKSPACES);
                    } else if (!has_item(CIEL_TB_ITEM_PINNED)) {
                        insert_item(CIEL_TB_ITEM_PINNED);
                    } else if (!has_item(CIEL_TB_ITEM_TRAY)) {
                        insert_item(CIEL_TB_ITEM_TRAY);
                    } else if (!has_item(CIEL_TB_ITEM_START)) {
                        insert_item(CIEL_TB_ITEM_START);
                    } else if (!has_item(CIEL_TB_ITEM_TASKS)) {
                        insert_item(CIEL_TB_ITEM_TASKS);
                    }
                }
                return true;
            }
            /* Remove */
            if (y >= list_y + 184 && y < list_y + 210 && tb.count > 1 &&
                selected_slot >= 0 && selected_slot < (int)tb.count) {
                /* Keep Start and Open windows safe from accidental full removal unless >1 */
                uint8_t k = tb.items[selected_slot].kind;
                if (k != CIEL_TB_ITEM_START && k != CIEL_TB_ITEM_TASKS) {
                    for (uint32_t i = (uint32_t)selected_slot; i + 1 < tb.count; i++)
                        tb.items[i] = tb.items[i + 1];
                    tb.count--;
                    if (selected_slot >= (int)tb.count)
                        selected_slot = (int)tb.count - 1;
                    return true;
                }
            }
        }
        return false;
    }

    /* Tray tab */
    if (y >= 100 && y < 224) {
        unsigned row = (unsigned)(y - 100) / 30;
        unsigned col = (x >= w / 2) ? 1u : 0u;
        unsigned i = row * 2 + col;
        if (i < sizeof(tray_inds) / sizeof(tray_inds[0])) {
            *shell_val ^= tray_inds[i].bit;
            return true;
        }
    }
    return false;
}

bool taskbar_settings_key(ciel_gui_event_t e, int tab,
                          int *shell_val, int *ux_val)
{
    (void)ux_val;
    if (e.ch >= '3' && e.ch <= '9') {
        *shell_val ^= tray_inds[e.ch - '3'].bit;
        return true;
    }
    if (e.ch == '0') {
        *shell_val ^= CIEL_HIDE_BATTERY;
        return true;
    }
    if (tab == 1) {
        if (e.code == CIEL_KEY_UP && selected_slot > 0) {
            selected_slot--;
            return true;
        }
        if (e.code == CIEL_KEY_DOWN && selected_slot + 1 < (int)tb.count) {
            selected_slot++;
            return true;
        }
    }
    return false;
}
