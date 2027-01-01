#ifndef CIEL_DESKTOP_THEME_H
#define CIEL_DESKTOP_THEME_H

#include <ciel/gfx/graphics.h>
#include <uapi/ciel/desktop.h>
#include <uapi/ciel/settings.h>

/* The public palette is shared with ring 3. Gloss and bevel shades are
 * private to the compositor and do not change the GUI theme ABI. */
typedef struct {
    ciel_gui_theme_t ui;
    color_t frame, shadow, gloss, title, title_base;
    color_t bevel, inactive, recess;
    color_t bar_top, bar_middle, bar_bottom, button;
    color_t prompt, cursor, tooltip;
    color_t sky_left, sky_right, horizon_left, horizon_right;
} desktop_palette_t;

extern const desktop_palette_t desktop_palettes[2][CIEL_THEME_COUNT];
extern const desktop_palette_t *desktop_colors;

bool desktop_dark_mode(void);
void desktop_set_dark_mode(bool dark);
void desktop_load_theme(unsigned preset, bool dark);

#define COLOR_ACCENT          (desktop_colors->ui.accent_light)
#define COLOR_ACCENT_DARK     (desktop_colors->ui.accent)
#define COLOR_ACCENT_TEXT     (desktop_colors->ui.accent_text)
#define COLOR_PANEL           (desktop_colors->ui.panel)
#define COLOR_PANEL_LIGHT     (desktop_colors->ui.panel_light)
#define COLOR_BORDER          (desktop_colors->ui.border)
#define COLOR_TEXT            (desktop_colors->ui.foreground)
#define COLOR_TEXT_DIM        (desktop_colors->ui.muted)
#define COLOR_TEXT_DARK       (desktop_colors->ui.foreground)
#define COLOR_WINDOW_BG       (desktop_colors->ui.background)
#define COLOR_TITLE_ACTIVE    (desktop_colors->title)
#define COLOR_TERMINAL_BG     (desktop_colors->ui.terminal_bg)
#define COLOR_TERMINAL_TEXT   (desktop_colors->ui.terminal_text)
#define COLOR_SELECTION       (desktop_colors->ui.selection)
#define COLOR_DANGER          (desktop_colors->ui.danger)
#define COLOR_OK              RGB(0x4c, 0xb8, 0x74)

#endif
