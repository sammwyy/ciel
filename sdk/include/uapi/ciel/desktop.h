#ifndef CIEL_UAPI_DESKTOP_H
#define CIEL_UAPI_DESKTOP_H

#include <stdint.h>
#include "apps.h"

/* Version 1: process-owned window handles and copied text-cell frames.
 * Version 2: bounded tiled XRGB8888 surfaces and the system color theme.
 * The theme syscall accepts the caller's struct size; zero selects the
 * original 40-byte palette for binaries built against the earlier ABI.
 * All fields have fixed widths; no kernel pointers cross this ABI. */
#define CIEL_GUI_COLS 80u
#define CIEL_GUI_ROWS 32u
#define CIEL_GUI_TEXT_SIZE (CIEL_GUI_COLS * CIEL_GUI_ROWS)
/* The text-cell compositor resolves these attributes against the current
 * palette, including cells retained across a session theme change. */
#define CIEL_CELL_SELECTION 0x4fu
#define CIEL_CELL_CURSOR    0xe0u
#define CIEL_GUI_IMAGE_WIDTH 320u
#define CIEL_GUI_IMAGE_HEIGHT 192u
#define CIEL_GUI_SURFACE_MAX_WIDTH 4096u
#define CIEL_GUI_SURFACE_MAX_HEIGHT 4096u
#define CIEL_GUI_TILE_MAX_WIDTH 64u
#define CIEL_GUI_TILE_MAX_HEIGHT 64u
#define CIEL_FRAME_BEGIN         0u
#define CIEL_FRAME_COMMIT        1u
#define CIEL_FRAME_CANCEL        2u
#define CIEL_FRAME_COMMIT_SCALED 3u

/* Cumulative since desktop start. Subtract unsigned samples across wrap. */
typedef struct {
    uint32_t frames, full_frames, slow_frames, compose_ms, present_ms;
    uint32_t pixels, commits, paint_ms, uploaded, changed, cancelled;
    uint32_t merged_moves, upload_bytes, write_combining;
} ciel_frame_stats_t;

/* Separate from FRAME_STATS so older callers retain their original buffer size.
 * Counters are cumulative from boot; the strings and flags are live state. */
typedef struct {
    uint32_t commands, kicks, dma_pixels, copies, fills, fallbacks;
    uint32_t timer_irqs, hardware_cursor;
    char renderer[20];
} ciel_scanout_stats_t;
#define CIEL_GUI_THEME_V1_SIZE 40u

#define CIEL_GUI_KEY    1u
#define CIEL_GUI_CLOSE  2u
#define CIEL_GUI_RESIZE 3u
#define CIEL_GUI_MOUSE  4u
#define CIEL_GUI_OUTPUT 5u
#define CIEL_GUI_CHILD_EXIT 6u
#define CIEL_GUI_TIMER  7u
#define CIEL_GUI_ACTIVATE 8u
#define CIEL_GUI_HANDLERS_CHANGED 9u
#define CIEL_GUI_HOVER 10u /* client x,y; -1,-1 when leaving the tracked area */
#define CIEL_GUI_BLUR 11u  /* focus lost or a press outside the client */
#define CIEL_GUI_FRAME 12u /* one-shot animation tick, code = desktop clock in ms */
#define CIEL_GUI_CLOSE_REQUEST 13u /* opt-in; window remains live until gui_close */
#define CIEL_GUI_THEME_CHANGED 14u /* reload the system palette */
#define CIEL_GUI_DROP 15u      /* code=ticket, ch=kind, x/y=client drop point */
#define CIEL_GUI_DRAG_SAVE 16u /* code=ticket, ch=kind; source writes to accepted folder */
#define CIEL_GUI_TRAY 17u /* code=mouse button, x/y=screen anchor just above taskbar */
#define CIEL_GUI_KEY_RELEASE 18u /* opt-in: code and ch from the matching key press */

enum {
    CIEL_WIN_NORMAL = 0, /* standard resizable, minimizable, maximizable window */
    CIEL_WIN_DIALOG = 1, /* always-on-top, fixed size, close button only */
    CIEL_WIN_POPUP  = 2, /* undecorated borderless, always-on-top, hidden from taskbar and Alt+Tab */
};

typedef struct {
    int32_t handle;
    uint32_t type; /* CIEL_WIN_* */
    int32_t x, y;  /* optional placement (-1 = auto) */
    char icon[CIEL_ICON_KEY_MAX]; /* optional titlebar icon, empty = unchanged */
} ciel_window_type_t;

enum {
    CIEL_TRAY_ANCHOR = 1, /* place the restored window above the icon */
    CIEL_TRAY_NOTIFY = 2, /* only deliver an event, do not raise the window */
    CIEL_TRAY_REMOVE = 4
};
typedef struct {
    int32_t handle;
    uint32_t flags;
    char icon[32]; /* system icon, empty for the window icon */
    char tooltip[48];
    char command[32]; /* optional right-click menu command */
} ciel_tray_item_t;

#define CIEL_DROP_FILES 1u
#define CIEL_DROP_EXPORT 2u
#define CIEL_DROP_MAX 2048u /* NUL-separated absolute paths, including the final NUL */

enum {
    CIEL_DRAG_TARGET, CIEL_DRAG_FILES, CIEL_DRAG_EXPORT, CIEL_DRAG_READ,
    CIEL_DRAG_FOLDER, CIEL_DRAG_CANCEL
};
typedef struct {
    uint32_t ticket, address, bytes;
} ciel_drag_request_t;

#define CIEL_KEY_BACKSPACE 8u
#define CIEL_KEY_TAB 9u
#define CIEL_KEY_ENTER 10u
#define CIEL_KEY_ESCAPE 27u
#define CIEL_KEY_UP 0x100u
#define CIEL_KEY_DOWN 0x101u
#define CIEL_KEY_LEFT 0x102u
#define CIEL_KEY_RIGHT 0x103u
#define CIEL_KEY_PAGEUP 0x106u
#define CIEL_KEY_PAGEDOWN 0x107u
#define CIEL_KEY_HOME 0x104u
#define CIEL_KEY_END 0x105u
#define CIEL_KEY_DELETE 0x109u
#define CIEL_KEY_F2 0x10cu
#define CIEL_KEY_F5 0x10fu
#define CIEL_KEY_F10 0x114u
#define CIEL_KEY_SHIFT 0x117u
#define CIEL_KEY_CTRL 0x118u
#define CIEL_KEY_ALT 0x119u
#define CIEL_MOD_CTRL 0x02u
#define CIEL_MOD_SHIFT 0x01u

/* MOUSE: code=pressed, mods low byte=held, next byte=released,
 * keyboard modifiers at bit 16 on button presses;
 * ch is the signed wheel delta. Movement is sent only during a drag. */
#define CIEL_MOUSE_KEYS(mods) ((mods) >> 16)
#define CIEL_GUI_MOUSE_LEFT 1u
#define CIEL_GUI_MOUSE_RIGHT 2u

typedef struct {
    uint32_t type;
    uint32_t code; /* KEY: keycode; MOUSE: pressed button mask */
    uint32_t ch;   /* printable ASCII character, or zero */
    uint32_t mods;
    int32_t x;     /* RESIZE: columns; MOUSE: client-relative x */
    int32_t y;     /* RESIZE: rows; MOUSE: client-relative y */
} ciel_gui_event_t;

typedef struct {
    uint32_t width;
    uint32_t height;
} ciel_gui_size_t;

/* The compositor copies one tightly packed XRGB8888 tile from user memory. */
typedef struct {
    uint32_t handle;
    uint32_t x, y;
    uint32_t width, height;
    uint32_t pixels;
} ciel_gui_tile_t;

typedef struct {
    uint32_t revision;
    uint32_t background, surface, foreground, muted;
    uint32_t accent, accent_text, border, selection, danger;
    uint32_t panel, panel_light, terminal_bg, terminal_text;
    uint32_t folder, file, accent_light;
} ciel_gui_theme_t;

typedef struct {
    uint32_t preset;
    ciel_gui_theme_t colors;
} ciel_theme_preview_t;

#define CIEL_DIRENT_FILE 1u
#define CIEL_DIRENT_DIR  2u
#define CIEL_DIRENT_SYMLINK 3u
#define CIEL_DIRENT_PIPE 4u
#define CIEL_DIRENT_CHAR 5u
#define CIEL_DIRENT_SOCKET 6u

typedef struct {
    char name[64];
    uint32_t type;
    uint64_t size;
} ciel_dirent_t;

typedef struct {
    uint32_t uptime_ms;
    uint32_t memory_total_kib;
    uint32_t memory_free_kib;
    uint32_t screen_width;
    uint32_t screen_height;
    uint32_t fs_nodes;
    char cpu[64];
    char platform[48];
    char clock[32];
} ciel_system_info_t;

#define CIEL_PROC_READY   1u
#define CIEL_PROC_RUNNING 2u
#define CIEL_PROC_BLOCKED 3u
#define CIEL_PROC_EXITED  4u

typedef struct {
    uint32_t pid, parent_pid;
    uint32_t state;   /* CIEL_PROC_* */
    int32_t status;   /* exit status once EXITED */
    uint32_t pages;   /* mapped 4 KiB user pages */
    uint32_t cpu_ms;  /* time spent running */
    char executable[CIEL_NAME_MAX], app_id[CIEL_NAME_MAX];
} ciel_process_info_t;

typedef struct {
    uint32_t private_kib, shared_kib; /* resident user mappings */
    uint32_t graphics_kib, cache_kib; /* window buffers and compositor copy */
} ciel_memory_info_t;

typedef struct {
    uint32_t limit_kib, graphics_limit_kib;
    uint32_t used_kib, graphics_kib; /* graphics included in used_kib */
} ciel_budget_t;

typedef struct {
    ciel_memory_info_t memory;
    char username[32];
    uint32_t threads; /* live userspace execution contexts */
    char tool[CIEL_NAME_MAX], icon[CIEL_ICON_KEY_MAX]; /* named dialog, if any */
} ciel_task_info_t;

typedef struct {
    char address[16], driver[32]; /* empty driver if not bound */
    uint16_t vendor_id, device_id;
    uint8_t class_code, subclass;
} ciel_pci_info_t;

/* Memory and CPU counters; *_ms values are monotonic since boot. */
typedef struct {
    uint32_t uptime_ms, idle_ms, user_ms;
    uint32_t memory_total_kib, memory_free_kib;
    uint32_t heap_total_kib, heap_used_kib;
    uint32_t user_kib;
    uint32_t processes, process_max; /* 0 max: no fixed slot limit */
} ciel_load_info_t;

/* Exact physical RAM breakdown across kernel and userland subsystems (KiB). */
typedef struct {
    uint32_t total_kib, managed_kib, used_kib, free_kib, peak_kib;
    uint32_t kernel_kib, reserved_kib;
    uint32_t framebuffer_kib, drivers_kib, dma_kib;
    uint32_t heap_arenas_kib, heap_used_kib, heap_free_kib, pagetables_kib;
    uint32_t user_private_kib, shared_libs_kib, shared_libs_cached_kib;
    uint32_t shared_libs_count, shared_libs_mapped_kib, shmem_kib;
    uint32_t ramfs_pages_kib, ramfs_total_kib;
    uint32_t page_cache_kib, block_cache_kib, preview_cache_kib, compressed_kib;
} ciel_memory_map_t;

#define CIEL_MAX_STATS_CPUS  16u
#define CIEL_MAX_STATS_DISKS 4u

typedef struct {
    uint32_t cpu_count;
    uint32_t uptime_ms, user_ms;
    uint32_t context_switches, interrupts, ap_jobs, kernel_threads;
    uint32_t l1d_kib, l1i_kib, l2_kib, l3_kib, cache_line_bytes;
    uint32_t core_idle_ms[CIEL_MAX_STATS_CPUS];
    uint8_t  core_apic_id[CIEL_MAX_STATS_CPUS];
    char     brand[48];
    char     fpu[24];
} ciel_cpu_stats_t;

typedef struct {
    char     name[24];
    uint32_t sector_size, size_mib;
    uint32_t read_ops, write_ops, flags; /* bit 0: read-only, bit 1: ISO */
    uint64_t read_bytes, write_bytes;
} ciel_disk_stat_t;

typedef struct {
    uint32_t uptime_ms;
    uint64_t disk_read_bytes, disk_write_bytes;
    uint32_t disk_read_ops, disk_write_ops;
    uint32_t disk_cache_hits, disk_cache_misses;
    uint32_t disk_cache_slots, disk_dirty_pages;
    uint32_t disk_count;
    ciel_disk_stat_t disks[CIEL_MAX_STATS_DISKS];
    uint64_t net_rx_bytes, net_tx_bytes;
    uint32_t net_rx_packets, net_tx_packets, net_tx_errors;
    uint32_t net_available, net_configured, net_ipv4;
    uint8_t  net_mac[6];
    uint8_t  net_pad[2];
} ciel_io_stats_t;

#define CIEL_GPU_FLAG_WC        (1u << 0)
#define CIEL_GPU_FLAG_HW_CURSOR (1u << 1)
#define CIEL_GPU_FLAG_ACCEL_2D  (1u << 2)
#define CIEL_GPU_FLAG_DMA       (1u << 3)
#define CIEL_GPU_FLAG_ACCEL_3D  (1u << 4)

typedef struct {
    char     adapter[32];
    char     renderer[20];
    char     renderer_3d[24];
    uint32_t width, height, bpp, pitch;
    uint32_t vram_total_kib, vram_used_kib, backbuffer_kib;
    uint32_t fb_phys, flags;
    uint32_t present_count, present_pixels, present_rects;
    uint32_t uptime_ms;
    uint32_t gpu_busy_us;
    uint32_t gpu3d_busy_us;
    uint32_t gpu3d_draws;
    uint32_t gpu3d_triangles;
} ciel_gpu_info_t;

#endif
