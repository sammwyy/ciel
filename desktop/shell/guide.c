#include "internal.h"
#include <ciel/gfx/graphics.h>

static bool guide_open;

static const struct {
    const char *keys;
    const char *desc;
} guide_entries[] = {
    {"Alt+Tab / Shift+Tab", "Switch open windows"},
    {"Super+Left / Right", "Snap window left / right"},
    {"Super+Up / Down", "Maximize / restore window"},
    {"Super+D", "Show / restore desktop"},
    {"Super+E / Super+T", "Open Files / Terminal"},
    {"Super+R / Super+F", "Run / Find"},
    {"Super+I", "Open Control Panel"},
    {"Super+L", "Lock screen"},
    {"Super+V", "Clipboard history"},
    {"Super+N", "Notification history & DND"},
    {"PrintScreen", "Capture screen to ~/Pictures"},
    {"Alt+PrintScreen", "Capture active window"},
    {"Ctrl+Shift+Esc", "Open Task Manager"},
    {"Alt+F4", "Close active window"},
};

#define GUIDE_COUNT (sizeof(guide_entries) / sizeof(guide_entries[0]))

static rect_t guide_bounds(void)
{
    rect_t space = wm_workspace();
    int w = MIN(460, space.w - 32);
    int h = MIN(380, space.h - 32);
    return rect_make(space.x + (space.w - w) / 2, space.y + (space.h - h) / 2, w, h);
}

void shell_guide_toggle(void)
{
    rect_t r = guide_bounds();
    guide_open = !guide_open;
    wm_expose_rect(rect_make(r.x - 4, r.y - 4, r.w + 8, r.h + 8));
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

void shell_draw_guide(void)
{
    if (!guide_open)
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t r = guide_bounds();
    gfx_fill_rect(r.x + 3, r.y + 4, r.w, r.h, desktop_colors->shadow);
    gfx_fill_rect(r.x, r.y, r.w, r.h, COLOR_PANEL);
    gfx_rect(r.x, r.y, r.w, r.h, desktop_colors->frame);

    rect_t hdr = rect_make(r.x + 1, r.y + 1, r.w - 2, 28);
    gfx_gradient_v(hdr.x, hdr.y, hdr.w, hdr.h, COLOR_TITLE_ACTIVE, desktop_colors->title_base);
    gfx_text_bold(hdr.x + 12, hdr.y + 6, "Keyboard Shortcuts", COLOR_ACCENT_TEXT);

    int y = r.y + 38;
    int col_desc = r.x + 188;
    for (size_t i = 0; i < GUIDE_COUNT && y + 18 < r.y + r.h - 28; i++) {
        if (i & 1)
            gfx_fill_rect(r.x + 8, y - 2, r.w - 16, 20, COLOR_PANEL_LIGHT);
        gfx_text_bold(r.x + 14, y, guide_entries[i].keys, COLOR_ACCENT_DARK);
        gfx_text(col_desc, y, guide_entries[i].desc, COLOR_TEXT);
        y += 22;
    }

    gfx_text(r.x + 14, r.y + r.h - 22, "Press Esc or click anywhere to close", COLOR_TEXT_DIM);
}
