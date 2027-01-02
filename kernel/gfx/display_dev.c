#include <ciel/gfx/graphics.h>
#include <ciel/device/input.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/heap.h>
#include <ciel/proc/process.h>
#include <ciel/tty/console.h>
#include <arch/platform.h>
#include <ciel/lib/string.h>

static uint32_t owner_pid;
static uintptr_t owner_fb_va;
static size_t owner_fb_bytes;
static unsigned pending_action;
static bool console_requested;

#define SEVT_CAP 16u
static ciel_session_event_t sevt_ring[SEVT_CAP];
static unsigned sevt_head, sevt_count;

void display_dev_wake(void)
{
    /* Wait-set checks display_dev_input_ready() directly on every wakeup/IRQ. */
}

bool display_dev_input_ready(uint32_t pid)
{
    return pid && owner_pid == pid &&
           (mouse_pending() || keyboard_pending() || sevt_count > 0);
}

void display_dev_post_event(uint32_t kind, uint32_t pid, uint32_t arg1, int32_t arg2)
{
    if (!owner_pid || sevt_count >= SEVT_CAP)
        return;
    unsigned tail = (sevt_head + sevt_count) % SEVT_CAP;
    sevt_ring[tail] = (ciel_session_event_t){ kind, pid, arg1, arg2 };
    sevt_count++;
    display_dev_wake();
}

static uint32_t cursor_cache[32 * 32];
static unsigned cursor_w, cursor_h;
static bool cursor_cached;

static uint32_t cursor_sample(unsigned x, unsigned y)
{
    if (!cursor_cached || x >= cursor_w || y >= cursor_h)
        return 0;
    return cursor_cache[y * cursor_w + x];
}

static void fill_info(ciel_disp_info_t *out)
{
    const fb_info_t *info = gfx_info();
    memset(out, 0, sizeof(*out));
    out->fb_addr     = (uint32_t)owner_fb_va;
    out->fb_bytes    = (uint32_t)owner_fb_bytes;
    out->width       = (uint32_t)info->width;
    out->height      = (uint32_t)info->height;
    out->bpp         = (uint32_t)info->bpp;
    out->pitch       = (uint32_t)info->pitch;
    out->uses_wc     = gfx_uses_wc() ? 1u : 0u;
    out->can_accel   = gfx_can_accel() ? 1u : 0u;
    out->fit_status  = gfx_fit_status();
    out->band_height = (uint32_t)info->band_h;
    out->buf_bpp     = (uint32_t)(info->buf_bpp ? info->buf_bpp : 32);
}

static bool map_owner_fb(void)
{
    const fb_info_t *info = gfx_info();
    if (!info->active || !info->back)
        return false;
    size_t bytes = gfx_buffer_bytes();
    if (!bytes)
        bytes = ALIGN_UP((size_t)info->width * (size_t)info->height * 4u, PAGE_SIZE);
    uintptr_t va = process_map_physical(info->back, bytes, true);
    if (!va)
        return false;
    owner_fb_va = va;
    owner_fb_bytes = bytes;
    return true;
}

static void unmap_owner_fb(uint32_t pid)
{
    if (owner_fb_va && owner_fb_bytes) {
        process_unmap_physical(pid, owner_fb_va, owner_fb_bytes);
        owner_fb_va = 0;
        owner_fb_bytes = 0;
    }
}

bool display_dev_active(void)
{
    return owner_pid != 0;
}

uint32_t display_dev_owner(void)
{
    return owner_pid;
}

void session_request_action(unsigned action)
{
    pending_action = action;
}

unsigned session_pending_action(void)
{
    unsigned a = pending_action;
    pending_action = 0;
    return a;
}

void session_console_handoff(bool enable)
{
    console_requested = enable;
    if (enable && !owner_pid && !console_active())
        gfx_shutdown(true);
}

bool session_console_requested(void)
{
    return console_requested;
}

int display_dev_acquire(ciel_disp_info_t *out)
{
    uint32_t pid = process_current_pid();
    if (!pid || !out)
        return CIEL_ERR_INVALID;
    if (owner_pid && owner_pid != pid)
        return CIEL_ERR_BUSY;
    if (owner_pid == pid && owner_fb_va) {
        fill_info(out);
        return 0;
    }
    if (!gfx_active() && !gfx_init_auto())
        return CIEL_ERR_NO_MEMORY;
    console_disable();
    console_requested = false;
    gfx_reconfigure_userland(true);
    if (!map_owner_fb()) {
        gfx_shutdown(true);
        return CIEL_ERR_NO_MEMORY;
    }
    owner_pid = pid;
    mouse_set_bounds(gfx_width(), gfx_height());
    fill_info(out);
    klog("[disp] acquired by pid %u (%ux%ux%u va=0x%08x)\n",
         pid, out->width, out->height, out->bpp, out->fb_addr);
    return 0;
}

int display_dev_release(bool restore_console)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    unmap_owner_fb(pid);
    owner_pid = 0;
    cursor_cached = false;
    gfx_shutdown(restore_console);
    klog("[disp] released by pid %u (console=%d)\n", pid, restore_console ? 1 : 0);
    return 0;
}

void display_dev_release_pid(uint32_t pid)
{
    if (!pid || owner_pid != pid)
        return;
    unmap_owner_fb(pid);
    owner_pid = 0;
    cursor_cached = false;
    /* Keep framebuffer memory freed immediately; console restoration is
     * triggered explicitly by svcmgr on manual stop so crash auto-restart
     * avoids flashing text mode. */
    gfx_shutdown(false);
    klog("[disp] auto-released on exit of pid %u\n", pid);
}

int display_dev_present(ciel_disp_present_t *req)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    if (!req)
        return CIEL_ERR_INVALID;
    gfx_set_band_y(req->band_y);
    if (req->full) {
        gfx_mark_all_dirty();
    } else if (req->count && req->rects_addr) {
        unsigned n = MIN(req->count, 32u);
        ciel_disp_rect_t rects[32];
        if (!process_user_buffer(req->rects_addr, n * sizeof(rects[0]), false))
            return CIEL_ERR_INVALID;
        memcpy(rects, (const void *)(uintptr_t)req->rects_addr, n * sizeof(rects[0]));
        for (unsigned i = 0; i < n; i++)
            gfx_mark_dirty(rects[i].x, rects[i].y, rects[i].w, rects[i].h);
    }
    req->present_ms = gfx_present();
    return 0;
}

int display_dev_input(ciel_disp_input_t *out)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    if (!out)
        return CIEL_ERR_INVALID;
    memset(out, 0, sizeof(*out));
    key_event_t ke;
    while (out->key_count < CIEL_DISP_MAX_KEYS && keyboard_poll(&ke)) {
        ciel_input_key_t *dst = &out->keys[out->key_count++];
        dst->code = ke.code;
        dst->scan = ke.scan;
        dst->generation = ke.generation;
        dst->ch = (uint8_t)ke.ch;
        dst->mods = ke.mods;
    }
    mouse_event_t me;
    while (mouse_poll(&me)) {
        if (!out->has_mouse) {
            out->has_mouse = 1;
            out->mouse.x = me.x;
            out->mouse.y = me.y;
            out->mouse.dx = me.dx;
            out->mouse.dy = me.dy;
            out->mouse.wheel = me.wheel;
            out->mouse.buttons = me.buttons;
            out->mouse.pressed = me.pressed;
            out->mouse.released = me.released;
            out->mouse.moved = me.moved ? 1 : 0;
            if (me.pressed || me.released || me.wheel)
                break;
        } else {
            out->mouse.x = me.x;
            out->mouse.y = me.y;
            out->mouse.dx += me.dx;
            out->mouse.dy += me.dy;
            out->mouse.wheel += me.wheel;
            out->mouse.buttons = me.buttons;
            out->mouse.pressed |= me.pressed;
            out->mouse.released |= me.released;
            out->mouse.moved |= me.moved ? 1 : 0;
            if (me.pressed || me.released || me.wheel)
                break;
        }
    }
    out->mouse_present = mouse_present() ? 1 : 0;
    out->mods = keyboard_mods();
    while (sevt_count && out->sevt_count < CIEL_DISP_MAX_SEVTS) {
        out->sevts[out->sevt_count++] = sevt_ring[sevt_head];
        sevt_head = (sevt_head + 1) % SEVT_CAP;
        sevt_count--;
    }
    return 0;
}

int display_dev_resize(ciel_disp_resize_t *req)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    if (!req)
        return CIEL_ERR_INVALID;
    unmap_owner_fb(pid);
    bool ok;
    if (!req->mode.width && !req->mode.height) {
        ok = gfx_set_fit(true);
        if (ok)
            gfx_poll_window(timer_ticks());
    } else {
        ok = gfx_resize(req->mode);
    }
    if (!map_owner_fb())
        return CIEL_ERR_NO_MEMORY;
    mouse_set_bounds(gfx_width(), gfx_height());
    fill_info(&req->info);
    return ok ? 0 : -1;
}

int display_dev_poll_window(ciel_disp_info_t *out)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    if (!out)
        return CIEL_ERR_INVALID;
    int old_w = gfx_width(), old_h = gfx_height();
    uint32_t *old_back = gfx_info()->back;
    if (!gfx_poll_window(timer_ticks()))
        return 0;
    if (gfx_width() != old_w || gfx_height() != old_h || gfx_info()->back != old_back) {
        unmap_owner_fb(pid);
        if (!map_owner_fb())
            return CIEL_ERR_NO_MEMORY;
        mouse_set_bounds(gfx_width(), gfx_height());
    }
    fill_info(out);
    return 1;
}

int display_dev_sleep(bool off)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    gfx_display_sleep(off);
    return 0;
}

int display_dev_cursor(const ciel_disp_cursor_t *req)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    if (!req)
        return CIEL_ERR_INVALID;
    if (req->hide) {
        gfx_hide_cursor();
        return 0;
    }
    if (req->pixels_addr) {
        if (!req->w || !req->h || req->w > 32 || req->h > 32)
            return CIEL_ERR_INVALID;
        size_t bytes = (size_t)req->w * (size_t)req->h * sizeof(uint32_t);
        if (!process_user_buffer(req->pixels_addr, bytes, false))
            return CIEL_ERR_INVALID;
        memcpy(cursor_cache, (const void *)(uintptr_t)req->pixels_addr, bytes);
        cursor_w = req->w;
        cursor_h = req->h;
        cursor_cached = true;
    } else if (!cursor_cached) {
        return -1;
    }
    bool ok = gfx_cursor(req->x, req->y, cursor_sample, cursor_w, cursor_h);
    return ok ? 0 : -1;
}

int display_dev_set_opts(ciel_disp_opts_req_t *req)
{
    uint32_t pid = process_current_pid();
    if (!pid || owner_pid != pid)
        return CIEL_ERR_ACCESS;
    if (!req)
        return CIEL_ERR_INVALID;
    unmap_owner_fb(pid);
    bool ok = gfx_set_display_opts(req->opts.band_mode, req->opts.buf16_mode);
    if (!map_owner_fb())
        return CIEL_ERR_NO_MEMORY;
    gfx_display_opts(&req->opts);
    fill_info(&req->info);
    return ok ? 0 : -1;
}
