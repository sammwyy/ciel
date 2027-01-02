#ifndef CIEL_UAPI_SETTINGS_H
#define CIEL_UAPI_SETTINGS_H

#include <stdint.h>

enum { CIEL_POWER_SAVER, CIEL_POWER_BALANCED, CIEL_POWER_PERFORMANCE, CIEL_POWER_COUNT };

enum { CIEL_SAVER_PIPES, CIEL_SAVER_LOGO, CIEL_SCREEN_OFF };
enum { CIEL_IDLE_PLAN = 0, CIEL_IDLE_NEVER = 65535 };

typedef struct {
    uint32_t saver;
    uint32_t start, sleep; /* minutes since last input, PLAN or NEVER */
} ciel_idle_t;

static inline unsigned ciel_idle_minutes(unsigned plan, unsigned minutes, int sleep)
{
    if (minutes != CIEL_IDLE_PLAN)
        return minutes;
    if (plan == CIEL_POWER_SAVER)
        return sleep ? 3 : 1;
    if (plan == CIEL_POWER_PERFORMANCE)
        return sleep ? 30 : 10;
    return sleep ? 10 : 5;
}

enum { CIEL_MEDIA_ASK, CIEL_MEDIA_READONLY, CIEL_MEDIA_IGNORE };

enum {
    CIEL_HIDE_ICONS = 1, CIEL_SINGLE_CLICK = 2,
    CIEL_HIDE_QUICK = 4, CIEL_CLOCK_SECONDS = 8,
    CIEL_LONG_NOTICES = 16, CIEL_NO_TOOLTIPS = 32,
    CIEL_NO_HISTORY = 64, CIEL_HIDE_RECENT = 128,
    CIEL_HIDE_DRIVES = 1u << 8, CIEL_HIDE_LAYOUT = 1u << 9,
    CIEL_HIDE_NETWORK = 1u << 10, CIEL_HIDE_VOLUME = 1u << 11,
    CIEL_HIDE_MEMORY = 1u << 12, CIEL_HIDE_CLOCK = 1u << 13,
    CIEL_HIDE_TRAY_APPS = 1u << 14,
    CIEL_HIDE_BATTERY = 1u << 15,
    CIEL_TRAY_MASK = 0xff00, CIEL_SHELL_MASK = 0xffff
};

enum {
    CIEL_UX_CLOCK_12H = 1,
    CIEL_UX_NATURAL_SCROLL = 2,
    CIEL_UX_FAST_REPEAT = 4,
    CIEL_UX_DARK_MODE = 8,
    CIEL_UX_TASKBAR_ICONS_ONLY = 16,
    CIEL_UX_TASKBAR_AUTOHIDE = 32,
    CIEL_UX_NO_CHIMES = 64,
    CIEL_UX_NO_NOTIFY_SFX = 128,
    CIEL_UX_WP_FIT_SHIFT = 8,
    CIEL_UX_WP_FIT_MASK = 0x300,
    CIEL_UX_UI_SCALE_SHIFT = 10,
    CIEL_UX_UI_SCALE_MASK = 0xC00,
    CIEL_UX_MASK = 0x0FFF
};

/* IPv4 addresses use network-order bit significance, as in net_config_t. */
typedef struct {
    uint32_t address, netmask, gateway, dns, dns2;
    uint32_t configured, available;
} ciel_net_settings_t;

#define CIEL_DNS_CACHE_MAX 16u

typedef struct {
    uint32_t dns1, dns2;
} ciel_dns_servers_t;

typedef struct {
    char name[64];
    uint8_t address[16];
    uint32_t ttl_sec;
    uint32_t type; /* 1 = A (IPv4), 28 = AAAA (IPv6) */
} ciel_dns_entry_t;

typedef struct {
    uint32_t count, capacity, hits, misses;
    uint32_t dns1, dns2;
    ciel_dns_entry_t entries[CIEL_DNS_CACHE_MAX];
} ciel_dns_cache_t;

typedef struct {
    uint32_t volume, muted;
} ciel_audio_settings_t;

#define CIEL_DISPLAY_MODES 128u
enum { CIEL_FIT_UNAVAILABLE, CIEL_FIT_FIXED, CIEL_FIT_AUTO };
enum { CIEL_OPT_AUTO = 0, CIEL_OPT_DISABLED = 1, CIEL_OPT_ENABLED = 2 };

typedef struct {
    uint32_t band_mode;    /* CIEL_OPT_AUTO / DISABLED / ENABLED */
    uint32_t buf16_mode;   /* CIEL_OPT_AUTO / DISABLED / ENABLED */
    uint32_t band_active;  /* output: 1 if tile-strip band composition active */
    uint32_t buf16_active; /* output: 1 if 16-bit RGB565 backbuffer active */
    uint32_t band_height;  /* output: band rows (0 if full-screen buffer) */
    uint32_t back_kib;     /* output: current RAM backbuffer size in KiB */
} ciel_display_opts_t;

typedef struct {
    uint16_t width, height, bpp, hz; /* hz == 0: timing controlled by the adapter */
} ciel_display_mode_t;

typedef struct {
    uint32_t count;
    ciel_display_mode_t current;
    ciel_display_mode_t modes[CIEL_DISPLAY_MODES];
} ciel_display_modes_t;

typedef struct {
    char host[64];
    uint32_t address;
} ciel_dns_probe_t;

typedef struct {
    char host[64];
    uint8_t address[16];
} ciel_dns6_probe_t;

#define CIEL_WALLPAPER_DEFAULT  0u /* Built-in default artwork in the current theme */
#define CIEL_WALLPAPER_SOLID    1u
#define CIEL_WALLPAPER_GRADIENT 2u
#define CIEL_WALLPAPER_PICTURE  3u
#define CIEL_WALLPAPER_COUNT    4u
#define CIEL_WALLPAPER_FILE "wallpaper.bin"
#define CIEL_WALLPAPER_SOLID_COLOR 0x243552u
#define CIEL_WALLPAPER_GRADIENT_TOP 0x482f70u
#define CIEL_WALLPAPER_GRADIENT_BOTTOM 0x161b30u

/* Uncompressed, opaque XRGB. Encoded images stay in ring 3. */
typedef struct {
    uint32_t width, height;
    char name[64];
    uint32_t pixels[];
} ciel_wallpaper_t;

enum {
    CIEL_THEME_SKY,
    CIEL_THEME_PINE,
    CIEL_THEME_SUNFLARE,
    CIEL_THEME_LAVANDA,
    CIEL_THEME_ROSE,
    CIEL_THEME_DUNE,
    CIEL_THEME_SCARLET,
    CIEL_THEME_PLATE,
    CIEL_THEME_COUNT
};
enum { CIEL_THEME_LIGHT_BIT = 0x100u, CIEL_THEME_DARK_BIT = 0x200u };

enum {
    CIEL_TB_ZONE_LEFT = 0,
    CIEL_TB_ZONE_CENTER = 1,
    CIEL_TB_ZONE_RIGHT = 2,
    CIEL_TB_ZONE_COUNT = 3
};

enum {
    CIEL_TB_ITEM_NONE = 0,
    CIEL_TB_ITEM_START = 1,
    CIEL_TB_ITEM_PINNED = 2,
    CIEL_TB_ITEM_WORKSPACES = 3,
    CIEL_TB_ITEM_TASKS = 4,
    CIEL_TB_ITEM_TRAY = 5,
    CIEL_TB_ITEM_DIVIDER = 6,
    CIEL_TB_ITEM_SPACER = 7,
    CIEL_TB_ITEM_SHOW_DESK = 8,
    CIEL_TB_ITEM_KIND_COUNT
};

#define CIEL_TB_MAX_ITEMS 12u

enum {
    CIEL_TB_FLAG_HIDE_WORKSPACES = 1u << 0,
    CIEL_TB_FLAG_COMPACT_HEIGHT  = 1u << 1,
    CIEL_TB_FLAG_TALL_HEIGHT     = 1u << 2,
    CIEL_TB_FLAG_SHOW_ALL_WS     = 1u << 3,
    CIEL_TB_FLAG_HIDE_START_TEXT = 1u << 4,
    CIEL_TB_FLAG_MASK            = 0x1Fu
};

typedef struct {
    uint8_t kind;
    uint8_t zone;
} ciel_tb_slot_t;

typedef struct {
    uint32_t flags;
    uint32_t count;
    ciel_tb_slot_t items[CIEL_TB_MAX_ITEMS];
} ciel_taskbar_layout_t;

#endif
