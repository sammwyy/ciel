#include "internal.h"
#include <ciel/proc/process.h>
#include <ciel/tty/console.h>
#include <ciel/user_window.h>
#include <uapi/ciel/errors.h>

/* This is only the consent UI. It never receives a disk operation or a
 * sector buffer. The process service owns the grant. */
static unsigned requester;
static int decision;
static uint64_t opened;

static bool focused(unsigned pid)
{
    unsigned terminal;
    window_t *w = wm_focused();
    if (w && desktop_user_window_pid(w) == pid)
        return true;
    if (!process_foreground_terminal(pid, &terminal))
        return false;
    return terminal ? w && desktop_user_window_pid(w) == terminal : console_active();
}

int shell_disk_prompt(unsigned pid)
{
    if (requester) {
        if (requester != pid)
            return CIEL_ERR_BUSY;
        if (decision != CIEL_AGAIN)
            requester = 0;
        return decision;
    }
    if (!focused(pid) || wm_pointer_captured())
        return CIEL_ERR_ACCESS;
    requester = pid;
    opened = timer_ticks();
    decision = CIEL_AGAIN;
    if (console_active()) {
        console_write("\n[Ciel] Allow Disk Manager to manage disks until it exits?\n"
                      "Includes mounting, formatting and deleting partitions.\n"
                      "Ctrl+Enter: allow   Esc: view only\n");
    } else {
        shell_tooltip_hide();
        wm_invalidate_all();
    }
    klog("[disk] access prompt pid=%u\n", pid);
    return decision;
}

void shell_disk_release(unsigned pid)
{
    if (pid && requester == pid) {
        requester = 0;
        if (!console_active())
            wm_invalidate_all();
    }
}

static bool active(void)
{
    return requester && decision == CIEL_AGAIN;
}

static void answer(bool allow)
{
    uint64_t elapsed = timer_ticks() - opened;
    if (allow && elapsed < 400)
        return;
    decision = allow && elapsed < 30000 && focused(requester) ? 0 : CIEL_ERR_ACCESS;
    if (!console_active())
        wm_invalidate_all();
    klog("[disk] pid=%u %s\n", requester, decision ? "view only" : "authorized");
}

void shell_disk_tick(void)
{
    if (active() && (!focused(requester) || timer_ticks() - opened >= 30000))
        answer(false);
}

bool shell_disk_key(const key_event_t *ev)
{
    if (!active())
        return false;
    if (ev->code == KEY_ESCAPE || ev->code == KEY_ENTER)
        answer(ev->code == KEY_ENTER && (ev->mods & KMOD_CTRL));
    return true;
}

static rect_t dialog(void)
{
    rect_t area = wm_workspace();
    return rect_make((area.w - 488) / 2, (area.h - 204) / 2, 488, 204);
}

static rect_t button(bool allow)
{
    rect_t r = dialog();
    return rect_make(r.x + (allow ? 352 : 230), r.y + 160, 112, 30);
}

bool shell_disk_mouse(const mouse_event_t *ev)
{
    if (!active())
        return false;
    if (ev->pressed & MOUSE_LEFT) {
        if (rect_contains(button(true), ev->x, ev->y))
            answer(true);
        else if (rect_contains(button(false), ev->x, ev->y))
            answer(false);
    }
    return true;
}

void shell_draw_disk_prompt(void)
{
    if (!active())
        return;
    shell_damage.overlay_visible = true;
    gfx_clip_reset();
    rect_t r = dialog();
    widget_panel(r, COLOR_PANEL, desktop_colors->frame);
    gfx_gradient_v(r.x + 1, r.y + 1, r.w - 2, 26, COLOR_TITLE_ACTIVE, COLOR_ACCENT_DARK);
    widget_text_centered(rect_make(r.x, r.y, r.w, 28), "Ciel  /  Administrator approval", COLOR_ACCENT_TEXT);
    widget_icon_name(r.x + 16, r.y + 40, 40, "lock");
    gfx_text(r.x + 68, r.y + 41, "Allow Disk Manager to manage disks?", COLOR_TEXT);
    gfx_text(r.x + 68, r.y + 64, "System application  /  org.ciel.diskman", COLOR_TEXT_DIM);
    gfx_text(r.x + 18, r.y + 94, "Includes mounting, formatting and deleting partitions.", COLOR_TEXT);
    gfx_text(r.x + 18, r.y + 116, "Permission ends when this instance exits.", COLOR_TEXT);
    gfx_hline(r.x + 14, r.y + 143, r.w - 28, COLOR_BORDER);
    gfx_text(r.x + 16, r.y + 167, "Ctrl+Enter to approve", COLOR_TEXT_DIM);
    for (unsigned i = 0; i < 2; i++) {
        rect_t b = button(i);
        shell_draw_glossy_pill(b, COLOR_PANEL_LIGHT, COLOR_PANEL, COLOR_PANEL_LIGHT,
                               i ? COLOR_BORDER : COLOR_ACCENT_DARK);
        widget_text_centered(b, i ? "Allow" : "View only", COLOR_TEXT);
    }
}
