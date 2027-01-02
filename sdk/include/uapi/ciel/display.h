#ifndef CIEL_UAPI_DISPLAY_H
#define CIEL_UAPI_DISPLAY_H

#include <stdint.h>
#include "apps.h"
#include "settings.h"

/* Userland display and raw input ABI for Ring-3 display servers. */

typedef struct {
    uint32_t fb_addr;     /* virtual address of mapped back/band buffer */
    uint32_t fb_bytes;    /* mapped size in bytes (page-aligned) */
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;       /* hardware framebuffer pitch in bytes */
    uint32_t uses_wc;
    uint32_t can_accel;
    uint32_t fit_status;  /* CIEL_FIT_* */
    uint32_t band_height; /* 0 = full-screen buffer, >0 = band height in rows */
    uint32_t buf_bpp;     /* 16 = RGB565 buffer, 32 = XRGB8888 buffer */
} ciel_disp_info_t;

typedef struct {
    int32_t x, y, w, h;
} ciel_disp_rect_t;

typedef struct {
    uint32_t rects_addr;  /* pointer to ciel_disp_rect_t[count], or 0 when full != 0 */
    uint32_t count;
    uint32_t full;        /* non-zero marks entire screen dirty */
    uint32_t present_ms;  /* output: presentation duration in ms */
    int32_t  band_y;      /* when band_height > 0: top screen Y row mapped at row 0 */
} ciel_disp_present_t;

typedef struct {
    uint16_t code;
    uint16_t scan;
    uint16_t generation;
    uint8_t ch;
    uint8_t mods;
} ciel_input_key_t;

typedef struct {
    int32_t x, y;
    int32_t dx, dy;
    int32_t wheel;
    uint8_t buttons;
    uint8_t pressed;
    uint8_t released;
    uint8_t moved;
} ciel_input_mouse_t;

#define CIEL_DISP_MAX_KEYS 16u
#define CIEL_DISP_MAX_SEVTS 8u

enum {
    CIEL_SEVT_CHILD_EXIT       = 1,
    CIEL_SEVT_ACTIVATE         = 2,
    CIEL_SEVT_HANDLERS_CHANGED = 3,
};

typedef struct {
    uint32_t kind;
    uint32_t pid;
    uint32_t arg1;
    int32_t  arg2;
} ciel_session_event_t;

typedef struct {
    ciel_input_key_t keys[CIEL_DISP_MAX_KEYS];
    uint32_t key_count;
    ciel_input_mouse_t mouse;
    uint8_t mouse_present;
    uint8_t has_mouse;
    uint8_t mods;
    uint8_t sevt_count;
    ciel_session_event_t sevts[CIEL_DISP_MAX_SEVTS];
} ciel_disp_input_t;

typedef struct {
    ciel_display_mode_t mode; /* width=0, height=0 enables auto-fit if available */
    ciel_disp_info_t info;    /* output: updated mapping after mode switch */
} ciel_disp_resize_t;

typedef struct {
    ciel_display_opts_t opts; /* input: modes; output: resolved active state */
    ciel_disp_info_t info;    /* output: updated mapping after buffer reconfigure */
} ciel_disp_opts_req_t;

typedef struct {
    int32_t x, y;
    uint32_t w, h;
    uint32_t pixels_addr; /* pointer to w*h ARGB8888 pixels, or 0 to hide */
    uint32_t hide;
} ciel_disp_cursor_t;

typedef struct {
    uint32_t pid;
    uint32_t bytes;   /* input when update != 0 */
    uint32_t room;    /* output when update == 0 */
    uint32_t update;  /* 0 = query room, 1 = set graphics bytes */
} ciel_disp_gfx_budget_t;

/* Fixed-width catalog snapshot for Ring-3 shell / launcher / start menu. */
enum {
    CIEL_CAT_PERSONAL = 1u << 0,
    CIEL_CAT_SHORTCUT = 1u << 1,
    CIEL_CAT_CONFLICT = 1u << 2,
    CIEL_CAT_SINGLE   = 1u << 3,
    CIEL_CAT_AVAILABLE = 1u << 4,
};

typedef struct {
    uint32_t index;       /* input: entry index; output: total count when index == ~0u */
    uint32_t flags;       /* CIEL_CAT_* */
    uint32_t revision;
    uint32_t generation;  /* catalog_generation() */
    char id[64];
    char name[48];
    char version[24];
    char summary[96];
    char bundle[128];
    char exec[64];
    char category[32];
    char icon_name[32];
    char icon_key[CIEL_ICON_KEY_MAX];
} ciel_catalog_entry_t;

typedef struct {
    uint32_t index;
    uint32_t total;
    char path[CIEL_PATH_MAX];
} ciel_recent_entry_t;

typedef struct {
    uint32_t index;
    uint32_t total;
    uint32_t kind;
    uint32_t length;
    char text[128];
} ciel_clip_entry_t;

typedef struct {
    uint32_t kind;
    uint32_t reserved;
    char name[64];
} ciel_ipc_name_t;

#endif /* CIEL_UAPI_DISPLAY_H */
