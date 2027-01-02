/* Window manager, decorations and the application registry. */
#ifndef CIEL_WINDOW_MANAGER_H
#define CIEL_WINDOW_MANAGER_H

#include <ciel/fs/catalog.h>
#include <ciel/gfx/graphics.h>
#include <ciel/device/input.h>
#include <ciel/kernel.h>
#include <ciel/theme.h>
#include <ciel/types.h>

#define TASKBAR_HEIGHT 30
#define TITLEBAR_HEIGHT 22
#define WINDOW_BORDER 2
#define RESIZE_GRIP 20
#define WINDOW_MIN_W 180
#define WINDOW_MIN_H 120
#define WM_WORKSPACES 4

/* Windows */

typedef struct window window_t;

typedef struct {
    const char *name;
    void (*on_open)(window_t *w, const char *arg);
    void (*on_close)(window_t *w);
    void (*on_draw)(window_t *w, rect_t client);
    /* Return true when the event was consumed. */
    bool (*on_key)(window_t *w, const key_event_t *ev);
    bool (*on_mouse)(window_t *w, const mouse_event_t *ev, int lx, int ly);
    /* Called once per event loop iteration; return true to request a redraw. */
    bool (*on_tick)(window_t *w);
    /* Called after the frame changes size, so the app can recompute derived
     * layout (columns/rows, wrap width). Optional: most apps derive their
     * layout from the client rect on every draw and don't need this. */
    void (*on_resize)(window_t *w, rect_t client);
} app_class_t;

struct window {
    int                 id;
    char                title[64];
    rect_t              frame;
    rect_t              restore_frame;
    rect_t              preserved; /* unchanged screen pixels for one move */
    bool                maximized;
    bool                minimized;
    bool                desktop_hidden; /* minimised by "show desktop" */
    uint8_t             type;           /* CIEL_WIN_NORMAL, CIEL_WIN_DIALOG, CIEL_WIN_POPUP */
    uint8_t             workspace;      /* 0 .. WM_WORKSPACES-1 */
    const char         *icon_name;      /* titlebar/taskbar icon, or NULL */
    bool                needs_redraw;
    bool                awaiting_frame, retained;
    uint8_t             drop_kinds;
    uint32_t           *surface;
    size_t              surface_words;
    bool                surface_valid;
    const app_class_t  *cls;
    void               *priv;
    window_t           *below;      /* z-order: NULL for the bottom window */
    window_t           *above;      /* NULL for the top window             */
    window_t           *order_prev; /* creation order: stable taskbar order */
    window_t           *order_next;
};

void      wm_init(void);
window_t *wm_open(const app_class_t *cls, int width, int height,
                  const char *title, const char *arg);
void      wm_close(window_t *win);
void      wm_request_close(window_t *win);
void      wm_focus(window_t *win);
window_t *wm_focused(void);
void      wm_invalidate(window_t *win);
void      wm_invalidate_all(void);
void      wm_display_changed(void);
bool      wm_any_dirty(void);
/* True when the whole desktop must be repainted (opening a window, focus or
 * z-order changes). Clears the flag. */
bool      wm_take_full_redraw(void);
/* Rectangles a moved/closed/minimised window uncovered since the last call;
 * the wallpaper (and anything else under them) needs repainting there.
 * Returns the number written to `out` (capped at `max`) and clears them. */
size_t    wm_take_exposed(rect_t *out, size_t max);
/* Repaint `r` from the wallpaper up on the next frame, e.g. after an overlay
 * drawn on top of the windows (menu, tooltip) goes away. */
void      wm_expose_rect(rect_t r);
void      wm_expose(rect_t r);
void      wm_draw_window(window_t *win, rect_t damage);
bool      wm_window_cached(const window_t *win);
void      wm_blit_window(window_t *win);
void      wm_drop_cache(window_t *win);
void      wm_reclaim_cache(size_t target_bytes);
rect_t    wm_client_rect(const window_t *win);
void      wm_set_title(window_t *win, const char *title);
void      wm_set_type(window_t *win, uint8_t type);
bool      wm_in_taskbar(const window_t *win);
size_t    wm_taskbar_count(void);
bool      wm_on_workspace(const window_t *win);
unsigned  wm_workspace_index(void);
void      wm_workspace_switch(unsigned index);
void      wm_window_move_workspace(window_t *win, unsigned index);
bool      wm_workspace_has_windows(unsigned index);
void      wm_set_taskbar_reserved(int height);
void      wm_cycle_focus(void);
void      wm_toggle_minimize(window_t *win);
void      wm_toggle_maximize(window_t *win);
/* Fill the workspace (also from a snapped half). */
void      wm_maximize(window_t *win);
/* Tile into the left (side < 0) or right (side > 0) half of the workspace. */
void      wm_snap(window_t *win, int side);
/* Minimise every window, or restore the ones that call minimised. */
void      wm_show_desktop(void);

/* Iteration in z-order, bottom first, or stable creation order. */
window_t *wm_bottom(void);
window_t *wm_top(void);
window_t *wm_order_first(void);
size_t    wm_count(void);

/* Event routing (called by the desktop loop). Returns true when consumed. */
bool wm_handle_key(const key_event_t *ev);
bool wm_handle_mouse(const mouse_event_t *ev);
bool wm_pointer_captured(void);
void wm_drag_icon(int x, int y, const char *path);
bool wm_drag_mouse(const mouse_event_t *ev);
bool wm_drag_escape(void);
bool wm_drag_over_target(int x, int y);
void wm_drag_cancel(void);
void wm_flush_drag(void);

typedef enum {
    WM_CURSOR_ARROW = 0,
    WM_CURSOR_EW,
    WM_CURSOR_NS,
    WM_CURSOR_NWSE,
    WM_CURSOR_NESW,
    WM_CURSOR_MOVE,
} wm_cursor_t;

wm_cursor_t wm_cursor_at(int x, int y);
rect_t      wm_snap_preview_rect(void);

/* The area windows may occupy (the screen minus the taskbar). */
rect_t wm_workspace(void);

/* Decorations */

typedef enum {
    ICON_TERMINAL = 0,
    ICON_FOLDER,
    ICON_FILE,
    ICON_INFO,
    ICON_CHIP,
    ICON_POWER,
    ICON_RESTART,
    ICON_EDITOR,
    ICON_CIEL,
    ICON_BACK,
    ICON_FORWARD,
    ICON_UP,
    ICON_HOME,
    ICON_DRIVE,
    ICON_REFRESH,
    ICON_SAVE,
    ICON_NEW,
    ICON_UNDO,
    ICON_REDO,
    ICON_PLAY,
    ICON_PAUSE,
    ICON_VOLUME,
    ICON_VOLUME_MUTE,
    ICON_NETWORK,
    ICON_NETWORK_OFF,
    ICON_MEMORY,
    ICON_SETTINGS,
    ICON_TASKMGR,
    ICON_COMPUTER,
    ICON_APP,
    ICON_MENU_FOLDER,
    ICON_MUSIC,
    ICON_IMAGE,
    ICON_CALCULATOR,
    ICON_CALENDAR,
    ICON_CLOCK,
    ICON_DESKTOP,
    ICON_LOGOUT,
    ICON_USER,
    ICON_WARNING,
    ICON_ERROR,
    ICON_COUNT,
} icon_t;

void widget_icon(int x, int y, int size, icon_t icon);
/* Render a named icon as non-premultiplied ARGB into size*size words.
 * Returns false when no such icon exists. */
bool icon_render(const char *name, int size, uint32_t *out);
void icon_cache_clear(void);
/* Draw a build-time resource icon by its BMP filename stem (e.g. "test").
 * Returns false when no such resource exists. */
bool widget_icon_name(int x, int y, int size, const char *name);
void widget_panel(rect_t r, color_t fill, color_t border);
void widget_text_centered(rect_t r, const char *text, color_t color);

/* Applications */

void app_icon_draw(int x, int y, int size, const app_entry_t *app);

typedef enum {
    DESKTOP_WALLPAPER_DEFAULT,
    DESKTOP_WALLPAPER_SOLID,
    DESKTOP_WALLPAPER_GRADIENT,
    DESKTOP_WALLPAPER_PICTURE,
    DESKTOP_WALLPAPER_AURORA,
    DESKTOP_WALLPAPER_HORIZON,
} desktop_wallpaper_mode_t;

bool desktop_set_wallpaper(desktop_wallpaper_mode_t mode);
fs_result_t desktop_save_picture(ciel_wallpaper_t *picture);
desktop_wallpaper_mode_t desktop_wallpaper_mode(void);

/* Used by applications to raise a transient message on the desktop. */
void desktop_notify(const char *fmt, ...) PRINTFLIKE(1, 2);

#endif /* CIEL_WINDOW_MANAGER_H */
