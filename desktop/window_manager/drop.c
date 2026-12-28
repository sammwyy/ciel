#include "internal.h"
#include <arch/platform.h>
#include <ciel/desktop_shell.h>
#include <ciel/fs/path.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <uapi/ciel/errors.h>

/* One physical pointer, one offer. Only the two live windows involved
 * can use its ticket. No user pointers or filesystem nodes are retained. */
enum { IDLE, PRESSED, ARMED, OFFERED, SAVING };
static struct {
    window_t *source, *target;
    int x, y, phase;
    bool moved;
    unsigned ticket, kind, bytes;
    uint64_t expires;
    char *data;
} drag;
static unsigned serial;

static void release_outside(void)
{
    if (drag.source)
        wm_drag_notify(drag.source, (ciel_gui_event_t){
            .type = CIEL_GUI_MOUSE, .mods = MOUSE_LEFT << 8, .x = -1, .y = -1
        });
}

void wm_drag_cancel(void)
{
    if (!drag.phase)
        return;
    if (drag.data)
        kfree(drag.data);
    memset(&drag, 0, sizeof(drag));
}

void wm_drag_forget(window_t *win)
{
    if (win == drag.source || win == drag.target)
        wm_drag_cancel();
}

void wm_drag_tick(uint64_t now)
{
    if (drag.expires && now >= drag.expires)
        wm_drag_cancel();
}

bool wm_drag_escape(void)
{
    bool active = drag.phase == ARMED;
    if (active)
        release_outside();
    wm_drag_cancel();
    return active;
}

bool wm_drag_over_target(int x, int y)
{
    if (drag.phase != ARMED || !drag.moved || !rect_contains(wm_workspace(), x, y))
        return false;
    window_t *win = wm_window_at(x, y);
    if (!win)
        return drag.source != NULL;
    return win != drag.source && (win->drop_kinds & drag.kind) &&
           rect_contains(wm_client_rect(win), x, y) && !rect_contains(wm_resize_grip_rect(win), x, y);
}

void wm_drag_press(window_t *win, int x, int y)
{
    wm_drag_cancel();
    drag.source = win;
    drag.x = x;
    drag.y = y;
    drag.phase = PRESSED;
}

static bool valid_paths(const char *paths, unsigned bytes)
{
    if (!bytes || bytes > CIEL_DROP_MAX || paths[bytes - 1])
        return false;
    for (unsigned at = 0; at < bytes;) {
        const char *path = paths + at;
        char clean[CIEL_PATH_MAX];
        if (*path != '/' || !path[1])
            return false;
        path_normalize(path, clean, sizeof(clean));
        if (strcmp(path, clean))
            return false;
        at += strlen(path) + 1;
    }
    return true;
}

static int arm(unsigned kind, const char *paths, unsigned bytes)
{
    if (bytes > CIEL_DROP_MAX)
        return CIEL_ERR_INVALID;
    char *data = kmalloc(CIEL_PATH_MAX + bytes);
    if (!data)
        return CIEL_ERR_NO_MEMORY;
    if (kind == CIEL_DROP_FILES) {
        memcpy(data, paths, bytes);
        if (!valid_paths(data, bytes)) {
            kfree(data);
            return CIEL_ERR_INVALID;
        }
    }
    drag.data = data;
    drag.bytes = bytes;
    drag.kind = kind;
    drag.phase = ARMED;
    if (++serial > INT32_MAX)
        serial = 1;
    drag.ticket = serial;
    return serial;
}

void wm_drag_icon(int x, int y, const char *path)
{
    wm_drag_press(NULL, x, y);
    if (arm(CIEL_DROP_FILES, path, strlen(path) + 1) < 0)
        wm_drag_cancel();
}

static int save_to(const char *directory, unsigned bytes)
{
    char path[CIEL_PATH_MAX], clean[CIEL_PATH_MAX];
    if (!bytes || bytes > sizeof(path))
        return CIEL_ERR_INVALID;
    memcpy(path, directory, bytes);
    if (path[0] != '/' || path[bytes - 1] || strlen(path) + 1 != bytes)
        return CIEL_ERR_INVALID;
    path_normalize(path, clean, sizeof(clean));
    if (strcmp(path, clean))
        return CIEL_ERR_INVALID;
    memmove(drag.data + bytes, drag.data, drag.bytes);
    memcpy(drag.data, path, bytes);
    drag.bytes += bytes;
    drag.phase = SAVING;
    drag.expires = timer_ticks() + 5000;
    wm_drag_notify(drag.source, (ciel_gui_event_t){
        .type = CIEL_GUI_DRAG_SAVE, .code = drag.ticket, .ch = drag.kind
    });
    return 0;
}

int wm_drag_request(window_t *win, unsigned op, const ciel_drag_request_t *r)
{
    if (op == CIEL_DRAG_TARGET) {
        if (r->bytes & ~(CIEL_DROP_FILES | CIEL_DROP_EXPORT))
            return CIEL_ERR_INVALID;
        win->drop_kinds = r->bytes;
        if (win == drag.target && !(win->drop_kinds & drag.kind))
            wm_drag_cancel();
        return 0;
    }
    if (op == CIEL_DRAG_FILES || op == CIEL_DRAG_EXPORT) {
        if (drag.phase != PRESSED || win != drag.source || win != wm_focused())
            return CIEL_ERR_ACCESS;
        return op == CIEL_DRAG_FILES ? arm(CIEL_DROP_FILES, (const char *)r->address, r->bytes)
                                     : arm(CIEL_DROP_EXPORT, NULL, 0);
    }
    if (!drag.ticket || r->ticket != drag.ticket || (win != drag.target && win != drag.source))
        return CIEL_ERR_ACCESS;
    if (op == CIEL_DRAG_CANCEL) {
        wm_drag_cancel();
        return 0;
    }
    if (drag.phase == OFFERED && win == drag.target && drag.kind == CIEL_DROP_EXPORT &&
        op == CIEL_DRAG_FOLDER)
        return save_to((const char *)r->address, r->bytes);
    if (op == CIEL_DRAG_READ && ((drag.phase == SAVING && win == drag.source) ||
        (drag.phase == OFFERED && win == drag.target && drag.kind == CIEL_DROP_FILES))) {
        unsigned bytes = drag.bytes;
        if (bytes > r->bytes)
            return CIEL_ERR_NO_SPACE;
        memcpy((char *)r->address, drag.data, bytes);
        wm_drag_cancel();
        return bytes;
    }
    return CIEL_ERR_ACCESS;
}

bool wm_drag_mouse(const mouse_event_t *ev)
{
    if (ev->pressed) {
        wm_drag_cancel();
        return false;
    }
    if (drag.phase == PRESSED && (ev->released & MOUSE_LEFT))
        wm_drag_cancel();
    if (drag.phase != ARMED)
        return false;
    int dx = ev->x - drag.x, dy = ev->y - drag.y;
    if (dx >= 5 || dx <= -5 || dy >= 5 || dy <= -5)
        drag.moved = true;
    window_t *target = wm_window_at(ev->x, ev->y);
    if (!(ev->released & MOUSE_LEFT))
        return target != drag.source;

    /* In-window drags retain their existing application semantics. */
    if (target == drag.source && !target) {
        shell_icon_release(ev->x, ev->y, drag.moved);
        wm_drag_cancel();
        return true;
    }
    if (target == drag.source && rect_contains(wm_client_rect(target), ev->x, ev->y)) {
        wm_drag_cancel();
        return false;
    }
    release_outside();
    if (!drag.source)
        shell_icon_release(ev->x, ev->y, true);
    if (wm_drag_over_target(ev->x, ev->y)) {
        if (!target) {
            char folder[CIEL_PATH_MAX];
            if (shell_drop_folder(ev->x, ev->y, folder) && !save_to(folder, strlen(folder) + 1))
                return true;
        } else {
            rect_t client = wm_client_rect(target);
            drag.target = target;
            drag.phase = OFFERED;
            drag.expires = timer_ticks() + 5000;
            wm_drag_notify(target, (ciel_gui_event_t){
                .type = CIEL_GUI_DROP, .code = drag.ticket, .ch = drag.kind,
                .x = ev->x - client.x, .y = ev->y - client.y
            });
            return true;
        }
    }
    wm_drag_cancel();
    return true;
}
