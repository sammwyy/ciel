/* Kernel bridge to the Ring-3 desktop server and pre-session login helpers. */
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/fs/storage.h>
#include <ciel/fs/vfs.h>
#include <ciel/gfx/graphics.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>
#include <uapi/ciel/errors.h>

bool desktop_available(void)
{
    return display_dev_active();
}

bool desktop_activate(uint32_t pid)
{
    if (!display_dev_active())
        return false;
    display_dev_post_event(CIEL_SEVT_ACTIVATE, pid, 0, 0);
    return true;
}

bool desktop_step(void *ctx) { (void)ctx; return false; }
uint64_t desktop_next_wakeup(void) { return UINT64_MAX; }

void desktop_handlers_changed(void)
{
    display_dev_post_event(CIEL_SEVT_HANDLERS_CHANGED, 0, 0, 0);
}

void desktop_pty_ready(uint32_t pid) { (void)pid; }
void desktop_user_window_memory(uint32_t pid, ciel_memory_info_t *info) { (void)pid; (void)info; }
void desktop_user_window_tool(uint32_t pid, ciel_task_info_t *info) { (void)pid; (void)info; }
void desktop_user_window_release(uint32_t pid) { (void)pid; }

void desktop_user_window_child_exit(uint32_t pid, uint32_t child, int status)
{
    display_dev_post_event(CIEL_SEVT_CHILD_EXIT, pid, child, status);
}

int desktop_user_window_ready(uint32_t pid, int handle) { (void)pid; (void)handle; return -1; }
int desktop_user_window_next(uint32_t pid, int handle, ciel_gui_event_t *event)
{
    (void)pid; (void)handle; (void)event;
    return -1;
}
void wm_reclaim_cache(size_t target_bytes) { (void)target_bytes; }
void desktop_notify(const char *fmt, ...) { (void)fmt; }

/* Never approve raw disk access without an active consent prompt. */
int shell_disk_prompt(unsigned pid) { (void)pid; return CIEL_ERR_ACCESS; }
void shell_disk_release(unsigned pid) { (void)pid; }
void shell_disk_tick(void) {}
bool shell_disk_key(const key_event_t *ev) { (void)ev; return false; }

/* Minimal helpers used by pre-session login.c before Ring-3 desktop starts. */
void shell_draw_wallpaper_art(rect_t area)
{
    gfx_gradient_v(area.x, area.y, area.w, area.h, 0x3b6ea5u, 0x1a365du);
}

fs_result_t session_sync(void)
{
    return storage_sync_all();
}

void desktop_shutdown(bool reboot)
{
    storage_sync_all();
    if (reboot)
        arch_reboot();
    else
        arch_shutdown();
}

static uint32_t login_cursor_pixel(unsigned x, unsigned y)
{
    static const char *const glyph[16] = {
        "#...............",
        "##..............",
        "#W#.............",
        "#WW#............",
        "#WWW#...........",
        "#WWWW#..........",
        "#WWWWW#.........",
        "#WWWWWW#........",
        "#WWWWWWW#.......",
        "#WWWWWWWW#......",
        "#WWWWW####......",
        "#WW#WW#.........",
        "#W#.#WW#........",
        "##..#WW#........",
        ".....##.........",
        "................",
    };
    if (y >= 16 || x >= 16)
        return 0;
    char c = glyph[y][x];
    if (c == '#') return 0xff000000u;
    if (c == 'W') return 0xffffffffu;
    return 0;
}

static int login_prev_cx, login_prev_cy;
static bool login_prev_sw;

void compositor_present(bool cursor_only, bool show_fps)
{
    (void)cursor_only; (void)show_fps;
    if (!gfx_active()) {
        login_prev_sw = false;
        return;
    }
    int mx = 0, my = 0;
    mouse_get_position(&mx, &my);
    if (login_prev_sw)
        gfx_mark_dirty(login_prev_cx, login_prev_cy, 16, 16);
    if (gfx_cursor(mx, my, login_cursor_pixel, 16, 16)) {
        login_prev_sw = false;
        gfx_present();
        return;
    }
    static uint32_t saved[16 * 16];
    int w = gfx_width(), h = gfx_height();
    uint32_t *fb = gfx_info()->back;
    if (!fb) {
        login_prev_sw = false;
        gfx_present();
        return;
    }
    for (int y = 0; y < 16; y++) {
        int py = my + y;
        if (py < 0 || py >= h) continue;
        for (int x = 0; x < 16; x++) {
            int px = mx + x;
            if (px < 0 || px >= w) continue;
            saved[y * 16 + x] = fb[py * w + px];
            uint32_t p = login_cursor_pixel((unsigned)x, (unsigned)y);
            if (p >> 24)
                fb[py * w + px] = p & 0x00ffffffu;
        }
    }
    gfx_mark_dirty(mx, my, 16, 16);
    gfx_present();
    for (int y = 0; y < 16; y++) {
        int py = my + y;
        if (py < 0 || py >= h) continue;
        for (int x = 0; x < 16; x++) {
            int px = mx + x;
            if (px < 0 || px >= w) continue;
            fb[py * w + px] = saved[y * 16 + x];
        }
    }
    login_prev_cx = mx;
    login_prev_cy = my;
    login_prev_sw = true;
}
