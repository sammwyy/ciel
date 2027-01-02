/* Ring-3 desktop IPC server listening on named service "ciel.desktop". */
#include <ciel/api.h>
#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop.h>
#include <ciel/desktop_shell.h>
#include <ciel/device/input.h>
#include <ciel/gfx/graphics.h>
#include <ciel/kernel.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ciel/preferences.h>
#include <ciel/proc/process.h>
#include <ciel/user_window.h>
#include <ciel/window_manager.h>
#include <uapi/ciel/desktop_ipc.h>

#define IPC_CLIENTS_SMALL  24u
#define IPC_CLIENTS_MEDIUM 40u
#define IPC_CLIENTS_LARGE  56u

typedef struct {
    bool     used;
    bool     wake_pending;
    int      fd;
    uint32_t pid;
    void    *shm;
    uint32_t shm_size;
    int      handles[8];
    unsigned handle_count;
} ipc_client_t;

static int listen_fd = -1;
static ipc_client_t *clients;
static unsigned max_clients;

static void track_handle(ipc_client_t *c, int handle)
{
    for (unsigned i = 0; i < c->handle_count; i++)
        if (c->handles[i] == handle)
            return;
    if (c->handle_count < ARRAY_SIZE(c->handles))
        c->handles[c->handle_count++] = handle;
}

static void untrack_handle(ipc_client_t *c, int handle)
{
    for (unsigned i = 0; i < c->handle_count; i++) {
        if (c->handles[i] == handle) {
            c->handles[i] = c->handles[--c->handle_count];
            return;
        }
    }
}

static void drop_client(ipc_client_t *c)
{
    if (!c->used)
        return;
    uint32_t pid = c->pid;
    if (c->shm)
        ciel_shared_unmap(c->shm);
    if (c->fd >= 0)
        ciel_close(c->fd);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
    if (pid)
        desktop_user_window_release(pid);
}

static void send_reply(ipc_client_t *c, uint32_t seq, int32_t status,
                       const void *data, uint32_t len)
{
    if (len > CIEL_DIPC_PAYLOAD_MAX)
        len = CIEL_DIPC_PAYLOAD_MAX;
    ciel_dipc_reply_t rep;
    memset(&rep, 0, sizeof(rep));
    rep.type = CIEL_DIPC_REPLY;
    rep.seq = seq;
    rep.status = status;
    rep.data_len = len;
    if (data && len)
        memcpy(rep.payload, data, len);
    ciel_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.descriptor = -1;
    msg.size = (uint32_t)(offsetof(ciel_dipc_reply_t, payload) + len);
    memcpy(msg.data, &rep, msg.size);
    for (int attempt = 0; attempt < 20; attempt++) {
        int r = ciel_message_send(c->fd, &msg);
        if (r != CIEL_AGAIN)
            break;
        ciel_wait_item_t w = { .kind = CIEL_WAIT_FD, .handle = c->fd, .events = CIEL_WRITABLE };
        if (ciel_wait_many(&w, 1, 10) <= 0 || (w.ready & CIEL_HANGUP))
            break;
    }
}

static void push_events(ipc_client_t *c)
{
    if (!c->used || !c->pid)
        return;
    c->wake_pending = false;
    for (unsigned i = 0; i < c->handle_count; ) {
        int h = c->handles[i];
        ciel_gui_event_t ev;
        bool removed = false;
        for (int burst = 0; burst < 16; burst++) {
            int nr = desktop_user_window_next(c->pid, h, &ev);
            if (nr < 0) {
                untrack_handle(c, h);
                removed = true;
                break;
            }
            if (nr == 0)
                break;
            ciel_dipc_event_t pkt = {
                .type = CIEL_DIPC_EVENT,
                .flags = 0,
                .handle = h,
                .event = ev,
            };
            ciel_message_t msg;
            memset(&msg, 0, sizeof(msg));
            msg.descriptor = -1;
            msg.size = sizeof(pkt);
            memcpy(msg.data, &pkt, sizeof(pkt));
            if (ciel_message_send(c->fd, &msg) < 0) {
                c->wake_pending = true;
                break;
            }
            if (ev.type == CIEL_GUI_CLOSE && desktop_user_window_ready(c->pid, h) < 0) {
                untrack_handle(c, h);
                removed = true;
                break;
            }
            if (burst == 15)
                c->wake_pending = true;
        }
        if (!removed)
            i++;
    }
}

void r3_ipc_wake_client(uint32_t pid)
{
    /* Defer event flushing until after desktop_step() / handle_message()
     * so desktop_user_window_next() never re-enters user_window.c mid-call. */
    for (unsigned i = 0; i < max_clients; i++)
        if (clients[i].used && clients[i].pid == pid)
            clients[i].wake_pending = true;
}

static void handle_message(ipc_client_t *c, const ciel_dipc_msg_t *m, uint32_t sender_pid, int attached_fd)
{
    if (!c->pid)
        c->pid = sender_pid;
    uint32_t pid = c->pid;
    int32_t status = -1;
    uint8_t out[CIEL_DIPC_PAYLOAD_MAX];
    uint32_t out_len = 0;

    switch (m->type) {
    case CIEL_DIPC_HELLO:
        if (attached_fd >= 0) {
            int sz = ciel_shared_size(attached_fd);
            if (sz <= 0) {
                status = -1;
                break;
            }
            /* Keep 16 KiB of desktop's 1.5 MiB shared VA window reserved for
             * every client slot plus 64 KiB for transient clipboard/image SHMs. */
            uint32_t mapped = 0;
            unsigned active = 0;
            for (unsigned i = 0; i < max_clients; i++) {
                if (&clients[i] != c && clients[i].used && clients[i].shm) {
                    mapped += clients[i].shm_size;
                    active++;
                }
            }
            uint32_t reserve = (max_clients - 1u - active) * CIEL_DIPC_SHM_SIZE;
            const uint32_t budget = 1536u * 1024u - 64u * 1024u;
            if ((uint32_t)sz > CIEL_DIPC_SHM_SIZE && mapped + (uint32_t)sz + reserve > budget) {
                status = -1;
                break;
            }
            if (c->shm) {
                ciel_shared_unmap(c->shm);
                c->shm = NULL;
                c->shm_size = 0;
            }
            void *p = ciel_shared_map(attached_fd, CIEL_MAP_READ | CIEL_MAP_WRITE);
            if (!p) {
                status = -1;
                break;
            }
            /* Mapping holds a kernel ref on the region; close attached_fd so
             * desktop.elf only consumes one FD per connected client. */
            c->shm = p;
            c->shm_size = (uint32_t)sz;
        }
        status = 0;
        break;

    case CIEL_DIPC_OPEN: {
        char title[64];
        strlcpy(title, (const char *)m->payload, sizeof(title));
        status = desktop_user_window_open(pid, title, (int)m->a, (int)m->b);
        if (status >= 0) {
            track_handle(c, status);
            c->wake_pending = true;
        }
        break;
    }
    case CIEL_DIPC_CLOSE:
        status = desktop_user_window_close(pid, m->handle);
        untrack_handle(c, m->handle);
        break;
    case CIEL_DIPC_RESIZE:
        status = desktop_user_window_resize(pid, m->handle, m->a, m->b);
        break;
    case CIEL_DIPC_SURFACE_SIZE: {
        ciel_gui_size_t sz;
        status = desktop_user_window_size(pid, m->handle, &sz);
        if (status == 0) {
            memcpy(out, &sz, sizeof(sz));
            out_len = sizeof(sz);
        }
        break;
    }
    case CIEL_DIPC_SURFACE_CONFIG:
        status = desktop_user_window_surface_config(pid, m->handle, m->a, m->b);
        break;
    case CIEL_DIPC_SURFACE_TILE: {
        ciel_gui_tile_t tile;
        memcpy(&tile, m->payload, sizeof(tile));
        size_t need = (size_t)tile.width * tile.height * sizeof(uint32_t);
        uint32_t off = m->c;
        if (c->shm && off <= c->shm_size && need <= c->shm_size - off)
            status = desktop_user_window_surface_tile(pid, &tile,
                         (const uint32_t *)((const uint8_t *)c->shm + off));
        break;
    }
    case CIEL_DIPC_SURFACE_UPDATE:
        status = desktop_user_window_surface_update(pid, m->handle, m->a);
        break;
    case CIEL_DIPC_PRESENT: {
        /* a = columns, b = rows, c = has_colors */
        size_t n = (size_t)m->a * m->b;
        size_t need = m->c ? n * 2 : n;
        if (c->shm && n && n <= CIEL_GUI_TEXT_SIZE && need <= c->shm_size) {
            const char *cells = (const char *)c->shm;
            const uint8_t *colors = m->c ? (const uint8_t *)c->shm + n : NULL;
            status = desktop_user_window_present(pid, m->handle, cells, n, m->a, colors);
        }
        break;
    }
    case CIEL_DIPC_BLIT: {
        size_t need = (size_t)m->a * m->b * sizeof(uint32_t);
        void *src = NULL;
        bool unmap_tmp = false;
        if (attached_fd >= 0) {
            int sz = ciel_shared_size(attached_fd);
            if (sz >= (int)need) {
                src = ciel_shared_map(attached_fd, CIEL_MAP_READ);
                unmap_tmp = src != NULL;
            }
        } else if (c->shm && need <= c->shm_size) {
            src = c->shm;
        }
        if (src)
            status = desktop_user_window_blit(pid, m->handle, (const uint32_t *)src, m->a, m->b);
        if (unmap_tmp)
            ciel_shared_unmap(src);
        break;
    }
    case CIEL_DIPC_HOVER:
        status = desktop_user_window_hover(pid, m->handle, m->a);
        break;
    case CIEL_DIPC_TIMER:
        status = desktop_user_window_timer(pid, m->handle, m->a);
        break;
    case CIEL_DIPC_THEME: {
        ciel_gui_theme_t theme;
        desktop_user_window_theme(&theme);
        unsigned bytes = m->a ? m->a : CIEL_GUI_THEME_V1_SIZE;
        if (bytes == CIEL_GUI_THEME_V1_SIZE)
            theme.revision = 1;
        if (bytes <= sizeof(theme) && bytes <= CIEL_DIPC_PAYLOAD_MAX) {
            memcpy(out, &theme, bytes);
            out_len = bytes;
            status = 0;
        }
        break;
    }
    case CIEL_DIPC_TRAY: {
        ciel_tray_item_t item;
        memcpy(&item, m->payload, sizeof(item));
        status = desktop_user_tray(pid, &item);
        break;
    }
    case CIEL_DIPC_DRAG: {
        ciel_drag_request_t req;
        memcpy(&req, m->payload, sizeof(req));
        if (c->shm && req.bytes <= c->shm_size) {
            req.address = (uint32_t)(uintptr_t)c->shm;
            status = desktop_user_drag(pid, m->handle, m->a, &req);
        } else if (!req.bytes) {
            status = desktop_user_drag(pid, m->handle, m->a, &req);
        }
        break;
    }
    case CIEL_DIPC_WINDOW_TYPE: {
        ciel_window_type_t req;
        memcpy(&req, m->payload, sizeof(req));
        status = desktop_user_window_type(pid, &req);
        break;
    }
    case CIEL_DIPC_WINDOW_DIALOG: {
        char icon[CIEL_ICON_KEY_MAX];
        strlcpy(icon, (const char *)m->payload, sizeof(icon));
        status = desktop_user_window_dialog(pid, icon);
        break;
    }
    case CIEL_DIPC_WINDOW_CONFIRM_CLOSE:
        status = desktop_confirm_close(pid, m->handle);
        break;
    case CIEL_DIPC_WINDOW_KEY_EDGES:
        status = desktop_key_edges(pid, m->handle);
        break;
    case CIEL_DIPC_REQUEST_FRAME:
        status = desktop_request_frame(pid, m->handle);
        break;
    case CIEL_DIPC_FRAME_STATS:
        memcpy(out, &frame_stats, sizeof(frame_stats));
        out_len = sizeof(frame_stats);
        status = 0;
        break;
    case CIEL_DIPC_THEME_GET:
        status = (int32_t)desktop_theme_id();
        break;
    case CIEL_DIPC_THEME_SET:
        status = desktop_set_theme(pid, m->a);
        if (status == 0)
            preferences_set(PREF_THEME, m->a);
        break;
    case CIEL_DIPC_THEME_PREVIEW: {
        unsigned raw = m->a;
        unsigned mode = desktop_dark_mode() ? 1u : 0u;
        if (raw & CIEL_THEME_DARK_BIT) { mode = 1u; raw &= ~CIEL_THEME_DARK_BIT; }
        else if (raw & CIEL_THEME_LIGHT_BIT) { mode = 0u; raw &= ~CIEL_THEME_LIGHT_BIT; }
        if (raw < CIEL_THEME_COUNT) {
            ciel_theme_preview_t sample = { .preset = m->a, .colors = desktop_palettes[mode][raw].ui };
            memcpy(out, &sample, sizeof(sample));
            out_len = sizeof(sample);
            status = 0;
        }
        break;
    }
    case CIEL_DIPC_WALLPAPER_GET:
        status = (int32_t)desktop_wallpaper_mode();
        break;
    case CIEL_DIPC_WALLPAPER_SET:
        if (m->a <= CIEL_WALLPAPER_PICTURE && desktop_set_wallpaper(m->a)) {
            preferences_set(PREF_BACKGROUND, m->a);
            status = 0;
        }
        break;
    case CIEL_DIPC_WALLPAPER_IMAGE:
        if (attached_fd >= 0) {
            int sz = ciel_shared_size(attached_fd);
            void *src = sz > (int)sizeof(ciel_wallpaper_t)
                            ? ciel_shared_map(attached_fd, CIEL_MAP_READ) : NULL;
            if (src) {
                const ciel_wallpaper_t *hdr = (const ciel_wallpaper_t *)src;
                size_t need = sizeof(*hdr) + (size_t)hdr->width * hdr->height * 4;
                if (hdr->width && hdr->width <= CIEL_GUI_IMAGE_WIDTH &&
                    hdr->height && hdr->height <= CIEL_GUI_IMAGE_HEIGHT &&
                    need <= (size_t)sz) {
                    ciel_wallpaper_t *copy = kmalloc(need);
                    if (copy) {
                        memcpy(copy, src, need);
                        fs_result_t r = desktop_save_picture(copy);
                        if (r == FS_OK) {
                            preferences_set(PREF_BACKGROUND, CIEL_WALLPAPER_PICTURE);
                            status = 0;
                        } else {
                            kfree(copy);
                            status = CIEL_ERR_IO;
                        }
                    } else {
                        status = CIEL_ERR_NO_MEMORY;
                    }
                }
                ciel_shared_unmap(src);
            }
        }
        break;
    case CIEL_DIPC_SHELL_GET:
        status = (int32_t)preferences_shell();
        break;
    case CIEL_DIPC_SHELL_SET: {
        unsigned mask = m->a >> 16, bits = m->a & 0xffffu;
        if (mask && !(mask & ~CIEL_SHELL_MASK) && !(bits & ~mask)) {
            preferences_set_shell((preferences_shell() & ~mask) | bits);
            status = 0;
        }
        break;
    }
    case CIEL_DIPC_UX_GET:
        status = (int32_t)preferences_ux();
        break;
    case CIEL_DIPC_UX_SET: {
        unsigned mask = m->a >> 16, bits = m->a & 0xffffu;
        if (mask && !(mask & ~CIEL_UX_MASK) && !(bits & ~mask)) {
            preferences_set_ux((preferences_ux() & ~mask) | bits);
            status = 0;
        }
        break;
    }
    case CIEL_DIPC_TASKBAR_GET:
        memcpy(out, preferences_taskbar(), sizeof(ciel_taskbar_layout_t));
        out_len = sizeof(ciel_taskbar_layout_t);
        status = 0;
        break;
    case CIEL_DIPC_TASKBAR_SET: {
        ciel_taskbar_layout_t tb;
        memcpy(&tb, m->payload, sizeof(tb));
        if (tb.count && tb.count <= CIEL_TB_MAX_ITEMS && !(tb.flags & ~CIEL_TB_FLAG_MASK)) {
            preferences_set_taskbar(&tb);
            status = 0;
        }
        break;
    }
    case CIEL_DIPC_IDLE_GET:
        memcpy(out, preferences_idle(), sizeof(ciel_idle_t));
        out_len = sizeof(ciel_idle_t);
        status = 0;
        break;
    case CIEL_DIPC_IDLE_SET: {
        ciel_idle_t idle;
        memcpy(&idle, m->payload, sizeof(idle));
        if (idle.saver <= CIEL_SAVER_LOGO && idle.start <= CIEL_IDLE_NEVER &&
            idle.sleep <= CIEL_IDLE_NEVER) {
            preferences_set_idle(&idle);
            status = 0;
        }
        break;
    }
    case CIEL_DIPC_IDLE_PREVIEW:
        if (m->a <= CIEL_SCREEN_OFF) {
            desktop_idle_preview(m->a);
            status = 0;
        }
        break;
    case CIEL_DIPC_DISPLAY_APPLY: {
        ciel_display_mode_t mode;
        memcpy(&mode, m->payload, sizeof(mode));
        desktop_idle_input();
        bool ok = (!mode.width && !mode.height)
                      ? (gfx_set_fit(true) && (gfx_poll_window(timer_ticks()), true))
                      : gfx_resize(mode);
        if (ok) {
            mouse_set_bounds(gfx_width(), gfx_height());
            wm_display_changed();
            preferences_save_display();
            status = 0;
        }
        break;
    }
    case CIEL_DIPC_DISPLAY_OPTS_SET: {
        ciel_display_opts_t opts;
        memcpy(&opts, m->payload, sizeof(opts));
        if (opts.band_mode <= CIEL_OPT_ENABLED && opts.buf16_mode <= CIEL_OPT_ENABLED) {
            desktop_idle_input();
            if (gfx_apply_display_opts(&opts)) {
                preferences_save_display_opts(opts.band_mode, opts.buf16_mode);
                wm_display_changed();
                memcpy(out, &opts, sizeof(opts));
                out_len = sizeof(opts);
                status = 0;
            }
        }
        break;
    }
    default:
        break;
    }

    if (attached_fd >= 0)
        ciel_close(attached_fd);
    if (!(m->flags & CIEL_DIPC_F_NOREPLY)) {
        send_reply(c, m->seq, status, out_len ? out : NULL, out_len);
        push_events(c);
    }
}

bool r3_ipc_init(void)
{
    unsigned cap = IPC_CLIENTS_SMALL;
    ciel_system_info_t si;
    if (ciel_sysinfo(&si) == 0) {
        if (si.memory_total_kib >= 30720u)
            cap = IPC_CLIENTS_LARGE;
        else if (si.memory_total_kib >= 14336u)
            cap = IPC_CLIENTS_MEDIUM;
    }
    clients = kcalloc(cap, sizeof(*clients));
    if (!clients) {
        cap = IPC_CLIENTS_SMALL;
        clients = kcalloc(cap, sizeof(*clients));
        if (!clients)
            return false;
    }
    max_clients = cap;
    for (unsigned i = 0; i < max_clients; i++)
        clients[i].fd = -1;
    listen_fd = ciel_ipc_bind(CIEL_DESKTOP_IPC_NAME);
    if (listen_fd < 0) {
        kfree(clients);
        clients = NULL;
        max_clients = 0;
        return false;
    }
    return true;
}

void r3_ipc_shutdown(void)
{
    for (unsigned i = 0; i < max_clients; i++)
        drop_client(&clients[i]);
    kfree(clients);
    clients = NULL;
    max_clients = 0;
    if (listen_fd >= 0) {
        ciel_close(listen_fd);
        listen_fd = -1;
    }
}

bool r3_ipc_poll(int timeout_ms)
{
    ciel_wait_item_t items[CIEL_WAIT_MAX];
    int slot_map[CIEL_WAIT_MAX];
    unsigned n = 0;

    items[n] = (ciel_wait_item_t){ .kind = CIEL_WAIT_DISPLAY, .handle = 0, .events = CIEL_EVENT };
    slot_map[n++] = -2;
    if (listen_fd >= 0) {
        items[n] = (ciel_wait_item_t){ .kind = CIEL_WAIT_FD, .handle = listen_fd, .events = CIEL_READABLE };
        slot_map[n++] = -1;
    }
    for (unsigned i = 0; i < max_clients && n < CIEL_WAIT_MAX; i++) {
        if (clients[i].used && clients[i].fd >= 0) {
            items[n] = (ciel_wait_item_t){ .kind = CIEL_WAIT_FD, .handle = clients[i].fd, .events = CIEL_READABLE };
            slot_map[n++] = (int)i;
        }
    }

    int ready = ciel_wait_many(items, n, timeout_ms);
    if (ready <= 0)
        return false;

    bool display_ready = false;
    for (unsigned i = 0; i < n; i++) {
        if (!items[i].ready)
            continue;
        if (slot_map[i] == -2) {
            display_ready = true;
            continue;
        }
        if (slot_map[i] == -1) {
            for (;;) {
                int cfd = ciel_ipc_accept(listen_fd);
                if (cfd < 0)
                    break;
                unsigned slot = max_clients;
                for (unsigned k = 0; k < max_clients; k++)
                    if (!clients[k].used) { slot = k; break; }
                if (slot == max_clients) {
                    ciel_close(cfd);
                    continue;
                }
                clients[slot].used = true;
                clients[slot].fd = cfd;
                clients[slot].pid = 0;
                clients[slot].shm = NULL;
                clients[slot].handle_count = 0;
            }
            continue;
        }
        ipc_client_t *c = &clients[slot_map[i]];
        bool dropped = false;
        for (;;) {
            ciel_message_t msg;
            memset(&msg, 0, sizeof(msg));
            msg.descriptor = -1;
            msg.size = sizeof(msg.data);
            int r = ciel_message_receive(c->fd, &msg);
            if (r == CIEL_AGAIN)
                break;
            if (r <= 0) {
                drop_client(c);
                dropped = true;
                break;
            }
            ciel_dipc_msg_t req;
            memset(&req, 0, sizeof(req));
            size_t copy = msg.size < sizeof(req) ? msg.size : sizeof(req);
            memcpy(&req, msg.data, copy);
            handle_message(c, &req, msg.sender_pid, msg.descriptor);
        }
        if (!dropped && (items[i].ready & CIEL_HANGUP))
            drop_client(c);
    }
    return display_ready;
}

void r3_ipc_flush_events(void)
{
    for (unsigned i = 0; i < max_clients; i++)
        if (clients[i].used && clients[i].pid && clients[i].wake_pending)
            push_events(&clients[i]);
}
