#include "internal.h"
#include <ciel/gfx/graphics.h>

#define SHADOW_PAD 8

static bool guide_open;

typedef struct {
    const char *keys;
    const char *desc;
} guide_row_t;

static const guide_row_t left_windows[] = {
    {"Alt+Tab", "Switch open windows"},
    {"Super+Left/Right", "Snap window left / right"},
    {"Super+Up/Down", "Maximize / restore window"},
    {"Super+D", "Show / restore desktop"},
    {"Alt+F4", "Close active window"},
};

static const guide_row_t left_editing[] = {
    {"Ctrl+Left/Right", "Move cursor by word"},
    {"Ctrl+Backspace", "Delete previous word"},
    {"Ctrl+Z / Ctrl+Y", "Undo / Redo in inputs"},
    {"Ctrl+Shift+C/V", "Copy / Paste in Terminal"},
    {"Ctrl+R", "Search shell history"},
};

static const guide_row_t right_system[] = {
    {"Super+E / Super+T", "Open Files / Terminal"},
    {"Super+R / Super+F", "Open Run / Find"},
    {"Super+I", "Open Control Panel"},
    {"Super+L", "Lock screen"},
    {"Super+V", "Clipboard history"},
    {"Super+N", "Notifications & DND"},
    {"PrintScreen", "Screenshot to ~/Pictures"},
    {"Alt+PrintScreen", "Capture active window"},
    {"Ctrl+Shift+Esc", "Open Task Manager"},
    {"Super+?", "Show this guide"},
};

static rect_t guide_bounds(void)
{
    rect_t space = wm_workspace();
    int w = MIN(676, space.w - 32);
    int h = MIN(396, space.h - 32);
    return rect_make(space.x + (space.w - w) / 2, space.y + (space.h - h) / 2, w, h);
}

static rect_t expose_bounds(rect_t r)
{
    return rect_make(r.x - SHADOW_PAD, r.y - SHADOW_PAD,
                     r.w + SHADOW_PAD * 2, r.h + SHADOW_PAD * 2);
}

void shell_guide_toggle(void)
{
    rect_t r = guide_bounds();
    guide_open = !guide_open;
    wm_expose_rect(expose_bounds(r));
}

bool shell_guide_key(const key_event_t *ev)
{
    if (!guide_open)
        return false;
    if (ev->code == KEY_ESCAPE || ev->code == KEY_ENTER || ev->code == ' ') {
        shell_guide_toggle();
        return true;
    }
    return true;
}

bool shell_guide_mouse(const mouse_event_t *ev)
{
    if (!guide_open)
        return false;
    if (ev->pressed)
        shell_guide_toggle();
    return true;
}

static int draw_section(int x, int y, int col_w, const char *heading,
                        const guide_row_t *rows, size_t count)
{
    gfx_text_bold(x, y, heading, COLOR_ACCENT);
    gfx_hline(x, y + 18, col_w, COLOR_BORDER);
    y += 26;

    for (size_t i = 0; i < count; i++) {
        int kw = gfx_text_bold_width(rows[i].keys) + 12;
        int cap_w = MIN(kw, 128);
        rect_t cap = rect_make(x, y, cap_w, 20);
        gfx_fill_rect(cap.x, cap.y, cap.w, cap.h, COLOR_WINDOW_BG);
        gfx_rect(cap.x, cap.y, cap.w, cap.h, COLOR_BORDER);
        gfx_hline(cap.x + 1, cap.y + 1, cap.w - 2, COLOR_PANEL_LIGHT);
        gfx_clip_push(rect_make(cap.x + 4, cap.y + 1, cap.w - 8, cap.h - 2));
        gfx_text_bold(cap.x + 6, cap.y + 2, rows[i].keys, COLOR_TEXT);
        gfx_clip_pop();

        int dx = x + 136;
        if (dx < x + col_w) {
            gfx_clip_push(rect_make(dx, y, x + col_w - dx, 20));
            gfx_text(dx, y + 2, rows[i].desc, COLOR_TEXT);
            gfx_clip_pop();
        }
        y += 25;
    }
    return y;
}

void shell_draw_guide(void)
{
    if (!guide_open)
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t r = guide_bounds();

    gfx_drop_shadow(r, 6, 120);
    gfx_fill_rect(r.x, r.y, r.w, r.h, COLOR_PANEL);
    gfx_rect(r.x, r.y, r.w, r.h, desktop_colors->frame);

    /* Header bar */
    rect_t hdr = rect_make(r.x + 1, r.y + 1, r.w - 2, 34);
    gfx_gradient_v(hdr.x, hdr.y, hdr.w, hdr.h, COLOR_TITLE_ACTIVE, desktop_colors->title_base);
    gfx_hline(hdr.x, hdr.y, hdr.w, desktop_colors->gloss);
    widget_icon(hdr.x + 10, hdr.y + 9, 16, ICON_INFO);
    gfx_text_bold(hdr.x + 32, hdr.y + 9, "Keyboard Shortcuts", COLOR_ACCENT_TEXT);
    const char *tag = "Quick Reference";
    gfx_text(hdr.x + hdr.w - gfx_text_width(tag) - 14, hdr.y + 9, tag, COLOR_ACCENT_TEXT);

    int pad = 16;
    int col_gap = 20;
    int col_w = (r.w - pad * 2 - col_gap) / 2;
    int left_x = r.x + pad;
    int right_x = left_x + col_w + col_gap;
    int top_y = r.y + 46;

    /* Vertical divider */
    gfx_vline(left_x + col_w + col_gap / 2, top_y, r.h - 86, COLOR_BORDER);

    int ly = draw_section(left_x, top_y, col_w, "Windows",
                          left_windows, ARRAY_SIZE(left_windows));
    draw_section(left_x, ly + 8, col_w, "Editing & Terminal",
                 left_editing, ARRAY_SIZE(left_editing));

    draw_section(right_x, top_y, col_w, "Desktop & Utilities",
                 right_system, ARRAY_SIZE(right_system));

    /* Footer bar */
    int fy = r.y + r.h - 32;
    gfx_fill_rect(r.x + 1, fy, r.w - 2, 31, COLOR_WINDOW_BG);
    gfx_hline(r.x + 1, fy, r.w - 2, COLOR_BORDER);
    const char *hint = "Press Esc or click anywhere to close";
    gfx_text(r.x + (r.w - gfx_text_width(hint)) / 2, fy + 8, hint, COLOR_TEXT_DIM);
}
