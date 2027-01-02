/* Ring-3 desktop IPC client backing libciel's GUI and desktop settings API. */
#include <ciel/api.h>
#include <ciel/desktop_ipc.h>
#include <ciel/syscall.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "arch/x86/invoke.h"

#define DIPC_EVQ_CAP 64u

typedef struct {
    int handle;
    ciel_gui_event_t ev;
} dipc_ev_slot_t;

static int dipc_fd = -1;
static int dipc_shm_fd = -1;
static void *dipc_shm = NULL;
static uint32_t dipc_shm_size = 0;
static uint32_t dipc_shm_off = 0;
static uint32_t dipc_seq = 1;
static dipc_ev_slot_t dipc_evq[DIPC_EVQ_CAP];
static unsigned dipc_evq_head = 0;
static unsigned dipc_evq_count = 0;
static int dipc_handles[8];
static unsigned dipc_handle_w[8];
static unsigned dipc_handle_h[8];
static unsigned dipc_handle_sw[8];
static unsigned dipc_handle_sh[8];
static unsigned char dipc_handle_sz_valid[8];
static unsigned char dipc_handle_configured[8];
static unsigned char dipc_handle_updating[8];
static unsigned dipc_handle_count = 0;
static unsigned char dipc_strict_budget = 0;

static int dipc_valid_ptr(const void *p)
{
    return (uintptr_t)p >= 0x40000000u;
}

static int dipc_find_handle(int handle)
{
    for (unsigned i = 0; i < dipc_handle_count; i++)
        if (dipc_handles[i] == handle)
            return (int)i;
    return -1;
}

static int dipc_has_handle(int handle)
{
    return dipc_find_handle(handle) >= 0;
}

static void dipc_invalidate_size(int handle)
{
    int idx = dipc_find_handle(handle);
    if (idx >= 0)
        dipc_handle_sz_valid[idx] = 0;
}

static void dipc_cache_size(int handle, unsigned w, unsigned h)
{
    int idx = dipc_find_handle(handle);
    if (idx >= 0 && w && h) {
        dipc_handle_w[idx] = w;
        dipc_handle_h[idx] = h;
        dipc_handle_sz_valid[idx] = 1;
    }
}

static void dipc_track_handle(int handle)
{
    if (dipc_has_handle(handle))
        return;
    if (dipc_handle_count < 8) {
        dipc_handles[dipc_handle_count] = handle;
        dipc_handle_w[dipc_handle_count] = 0;
        dipc_handle_h[dipc_handle_count] = 0;
        dipc_handle_sw[dipc_handle_count] = 0;
        dipc_handle_sh[dipc_handle_count] = 0;
        dipc_handle_sz_valid[dipc_handle_count] = 0;
        dipc_handle_configured[dipc_handle_count] = 0;
        dipc_handle_updating[dipc_handle_count] = 0;
        dipc_handle_count++;
    }
}

static void dipc_untrack_handle(int handle)
{
    for (unsigned i = 0; i < dipc_handle_count; i++) {
        if (dipc_handles[i] == handle) {
            unsigned last = --dipc_handle_count;
            dipc_handles[i] = dipc_handles[last];
            dipc_handle_w[i] = dipc_handle_w[last];
            dipc_handle_h[i] = dipc_handle_h[last];
            dipc_handle_sw[i] = dipc_handle_sw[last];
            dipc_handle_sh[i] = dipc_handle_sh[last];
            dipc_handle_sz_valid[i] = dipc_handle_sz_valid[last];
            dipc_handle_configured[i] = dipc_handle_configured[last];
            dipc_handle_updating[i] = dipc_handle_updating[last];
            return;
        }
    }
}

static int raw_ioctl(int fd, unsigned request, unsigned value)
{
    return invoke(CIEL_SYS_IOCTL, (unsigned)fd, request, value);
}

static int raw_wait_many(ciel_wait_item_t *items, unsigned count, int timeout_ms)
{
    return invoke(CIEL_SYS_WAIT_MANY, (unsigned)items, count, (unsigned)timeout_ms);
}

static void dipc_disconnect(void)
{
    if (dipc_shm) {
        ciel_shared_unmap(dipc_shm);
        dipc_shm = NULL;
    }
    if (dipc_shm_fd >= 0) {
        ciel_close(dipc_shm_fd);
        dipc_shm_fd = -1;
    }
    if (dipc_fd >= 0) {
        ciel_close(dipc_fd);
        dipc_fd = -1;
    }
    dipc_evq_head = 0;
    dipc_evq_count = 0;
    dipc_handle_count = 0;
    dipc_shm_size = 0;
    dipc_shm_off = 0;
}

static void dipc_push_event(int handle, const ciel_gui_event_t *ev)
{
    if (ev->type == CIEL_GUI_RESIZE)
        dipc_invalidate_size(handle);
    if (ev->type == CIEL_GUI_TIMER || ev->type == CIEL_GUI_HOVER) {
        for (unsigned i = 0; i < dipc_evq_count; i++) {
            unsigned idx = (dipc_evq_head + i) % DIPC_EVQ_CAP;
            if (dipc_evq[idx].handle == handle && dipc_evq[idx].ev.type == ev->type) {
                dipc_evq[idx].ev = *ev;
                return;
            }
        }
    }
    if (ev->type == CIEL_GUI_MOUSE && !ev->code && !(ev->mods >> 8) && !(int32_t)ev->ch &&
        dipc_evq_count > 0) {
        unsigned last = (dipc_evq_head + dipc_evq_count - 1u) % DIPC_EVQ_CAP;
        if (dipc_evq[last].handle == handle && dipc_evq[last].ev.type == CIEL_GUI_MOUSE &&
            !dipc_evq[last].ev.code && !(dipc_evq[last].ev.mods >> 8) &&
            !(int32_t)dipc_evq[last].ev.ch) {
            dipc_evq[last].ev = *ev;
            return;
        }
    }
    if (dipc_evq_count >= DIPC_EVQ_CAP) {
        dipc_evq_head = (dipc_evq_head + 1u) % DIPC_EVQ_CAP;
        dipc_evq_count--;
    }
    unsigned idx = (dipc_evq_head + dipc_evq_count) % DIPC_EVQ_CAP;
    dipc_evq[idx].handle = handle;
    dipc_evq[idx].ev = *ev;
    dipc_evq_count++;
}

static int dipc_pop_event(int handle, ciel_gui_event_t *out)
{
    int match = -1;
    for (unsigned i = 0; i < dipc_evq_count; i++) {
        unsigned idx = (dipc_evq_head + i) % DIPC_EVQ_CAP;
        if (handle < 0 || dipc_evq[idx].handle == handle) {
            if (dipc_evq[idx].ev.type != CIEL_GUI_TIMER) {
                match = (int)i;
                break;
            }
            if (match < 0)
                match = (int)i;
        }
    }
    if (match < 0)
        return 0;
    unsigned i = (unsigned)match;
    unsigned idx = (dipc_evq_head + i) % DIPC_EVQ_CAP;
    if (out)
        *out = dipc_evq[idx].ev;
    for (unsigned j = i; j + 1 < dipc_evq_count; j++) {
        unsigned a = (dipc_evq_head + j) % DIPC_EVQ_CAP;
        unsigned b = (dipc_evq_head + j + 1u) % DIPC_EVQ_CAP;
        dipc_evq[a] = dipc_evq[b];
    }
    dipc_evq_count--;
    return 1;
}

static int dipc_has_event(int handle)
{
    for (unsigned i = 0; i < dipc_evq_count; i++) {
        unsigned idx = (dipc_evq_head + i) % DIPC_EVQ_CAP;
        if (handle < 0 || dipc_evq[idx].handle == handle)
            return 1;
    }
    return 0;
}

/* Drain any already-queued packets from the desktop server. */
static int dipc_pump_nonblock(void)
{
    if (dipc_fd < 0)
        return -1;
    for (;;) {
        ciel_message_t msg;
        memset(&msg, 0, sizeof(msg));
        msg.descriptor = -1;
        msg.size = sizeof(msg.data);
        int r = ciel_message_receive(dipc_fd, &msg);
        if (r == CIEL_AGAIN)
            return 0;
        if (r <= 0) {
            dipc_disconnect();
            return -1;
        }
        if (msg.descriptor >= 0)
            ciel_close(msg.descriptor);
        if (msg.size >= sizeof(ciel_dipc_event_t)) {
            uint16_t type = 0;
            memcpy(&type, msg.data, sizeof(type));
            if (type == CIEL_DIPC_EVENT) {
                ciel_dipc_event_t ev;
                memcpy(&ev, msg.data, sizeof(ev));
                dipc_push_event(ev.handle, &ev.event);
            }
        }
    }
}

static int dipc_call_fd(uint16_t type, int32_t handle, uint32_t a, uint32_t b, uint32_t c,
                        const void *payload, uint32_t payload_len, int attach_fd,
                        void *reply_buf, uint32_t reply_cap, uint32_t *reply_len);

static int dipc_ensure(void)
{
    if (dipc_fd >= 0)
        return 1;
    int fd = raw_ioctl(0, CIEL_IOCTL_IPC_CONNECT, (unsigned)(uintptr_t)CIEL_DESKTOP_IPC_NAME);
    if (fd < 0)
        return 0;
    uint32_t want_shm = CIEL_DIPC_SHM_SIZE;
    ciel_system_info_t si;
    if (ciel_sysinfo(&si) == 0) {
        if (si.memory_total_kib >= 24576u)
            want_shm = CIEL_DIPC_SHM_LARGE;
        else if (si.memory_total_kib > 12288u)
            want_shm = CIEL_DIPC_SHM_MEDIUM;
    }
    dipc_fd = fd;
    while (want_shm >= CIEL_DIPC_SHM_SIZE) {
        int sfd = ciel_shared_create(want_shm);
        if (sfd >= 0) {
            void *shm = ciel_shared_map(sfd, CIEL_MAP_READ | CIEL_MAP_WRITE);
            if (shm) {
                if (dipc_call_fd(CIEL_DIPC_HELLO, 0, 0, 0, 0, NULL, 0, sfd, NULL, 0, NULL) >= 0) {
                    dipc_shm_fd = sfd;
                    dipc_shm = shm;
                    dipc_shm_size = want_shm;
                    dipc_shm_off = 0;
                    return 1;
                }
                ciel_shared_unmap(shm);
            }
            ciel_close(sfd);
        }
        if (want_shm == CIEL_DIPC_SHM_SIZE)
            break;
        want_shm >>= 1;
        if (want_shm < CIEL_DIPC_SHM_SIZE)
            want_shm = CIEL_DIPC_SHM_SIZE;
    }
    dipc_disconnect();
    return 0;
}

static int dipc_call_fd(uint16_t type, int32_t handle, uint32_t a, uint32_t b, uint32_t c,
                        const void *payload, uint32_t payload_len, int attach_fd,
                        void *reply_buf, uint32_t reply_cap, uint32_t *reply_len)
{
    if (dipc_fd < 0)
        return -1;
    if (payload_len > CIEL_DIPC_PAYLOAD_MAX)
        return CIEL_ERR_INVALID;

    uint32_t seq = dipc_seq++;
    if (!seq) seq = dipc_seq++;

    ciel_dipc_msg_t req;
    memset(&req, 0, sizeof(req));
    req.type = type;
    req.seq = seq;
    req.handle = handle;
    req.a = a;
    req.b = b;
    req.c = c;
    if (payload && payload_len)
        memcpy(req.payload, payload, payload_len);

    ciel_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.descriptor = attach_fd;
    msg.size = (uint32_t)(offsetof(ciel_dipc_msg_t, payload) + payload_len);
    memcpy(msg.data, &req, msg.size);

    for (;;) {
        int sr = ciel_message_send(dipc_fd, &msg);
        if (sr == 0)
            break;
        if (sr != CIEL_AGAIN) {
            dipc_disconnect();
            return -1;
        }
        ciel_wait_item_t w = { .kind = CIEL_WAIT_FD, .handle = dipc_fd, .events = CIEL_WRITABLE };
        int wr = raw_wait_many(&w, 1, 200);
        if (wr < 0 || (w.ready & CIEL_HANGUP)) {
            dipc_disconnect();
            return -1;
        }
    }

    for (;;) {
        ciel_message_t rx;
        memset(&rx, 0, sizeof(rx));
        rx.descriptor = -1;
        rx.size = sizeof(rx.data);
        int rr = ciel_message_receive(dipc_fd, &rx);
        if (rr == CIEL_AGAIN) {
            ciel_wait_item_t w = { .kind = CIEL_WAIT_FD, .handle = dipc_fd, .events = CIEL_READABLE };
            int wr = raw_wait_many(&w, 1, 5000);
            if (wr <= 0 || ((w.ready & CIEL_HANGUP) && !(w.ready & CIEL_READABLE))) {
                dipc_disconnect();
                return -1;
            }
            continue;
        }
        if (rr <= 0) {
            dipc_disconnect();
            return -1;
        }
        if (rx.descriptor >= 0)
            ciel_close(rx.descriptor);
        if (rx.size < 2)
            continue;
        uint16_t rtype = 0;
        memcpy(&rtype, rx.data, sizeof(rtype));
        if (rtype == CIEL_DIPC_EVENT && rx.size >= sizeof(ciel_dipc_event_t)) {
            ciel_dipc_event_t ev;
            memcpy(&ev, rx.data, sizeof(ev));
            dipc_push_event(ev.handle, &ev.event);
            continue;
        }
        if (rtype == CIEL_DIPC_REPLY && rx.size >= offsetof(ciel_dipc_reply_t, payload)) {
            ciel_dipc_reply_t rep;
            memset(&rep, 0, sizeof(rep));
            size_t copy = rx.size < sizeof(rep) ? rx.size : sizeof(rep);
            memcpy(&rep, rx.data, copy);
            if (rep.seq != seq)
                continue;
            uint32_t dlen = rep.data_len;
            if (dlen > CIEL_DIPC_PAYLOAD_MAX)
                dlen = CIEL_DIPC_PAYLOAD_MAX;
            if (reply_buf && reply_cap && dlen) {
                uint32_t n = dlen < reply_cap ? dlen : reply_cap;
                memcpy(reply_buf, rep.payload, n);
            }
            if (reply_len)
                *reply_len = dlen;
            return rep.status;
        }
    }
}

static int dipc_send_noreply(uint16_t type, int32_t handle, uint32_t a, uint32_t b, uint32_t c,
                             const void *payload, uint32_t payload_len)
{
    if (dipc_fd < 0)
        return -1;
    if (payload_len > CIEL_DIPC_PAYLOAD_MAX)
        return CIEL_ERR_INVALID;

    ciel_dipc_msg_t req;
    memset(&req, 0, sizeof(req));
    req.type = type;
    req.flags = CIEL_DIPC_F_NOREPLY;
    req.seq = 0;
    req.handle = handle;
    req.a = a;
    req.b = b;
    req.c = c;
    if (payload && payload_len)
        memcpy(req.payload, payload, payload_len);

    ciel_message_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.descriptor = -1;
    msg.size = (uint32_t)(offsetof(ciel_dipc_msg_t, payload) + payload_len);
    memcpy(msg.data, &req, msg.size);

    for (;;) {
        int sr = ciel_message_send(dipc_fd, &msg);
        if (sr == 0)
            return 0;
        if (sr != CIEL_AGAIN) {
            dipc_disconnect();
            return -1;
        }
        ciel_wait_item_t w = { .kind = CIEL_WAIT_FD, .handle = dipc_fd, .events = CIEL_WRITABLE };
        int wr = raw_wait_many(&w, 1, 200);
        if (wr < 0 || (w.ready & CIEL_HANGUP)) {
            dipc_disconnect();
            return -1;
        }
    }
}

static int dipc_sync_shm(void)
{
    if (!dipc_shm_off || dipc_fd < 0)
        return 0;
    dipc_shm_off = 0;
    return dipc_call_fd(CIEL_DIPC_HELLO, 0, 0, 0, 0, NULL, 0, -1, NULL, 0, NULL);
}

void ciel_dipc_on_budget(unsigned graphics_kib)
{
    if (graphics_kib)
        dipc_strict_budget = 1;
    (void)dipc_sync_shm();
}

static int dipc_call(uint16_t type, int32_t handle, uint32_t a, uint32_t b, uint32_t c,
                     const void *payload, uint32_t payload_len,
                     void *reply_buf, uint32_t reply_cap)
{
    if (!dipc_ensure())
        return -1;
    return dipc_call_fd(type, handle, a, b, c, payload, payload_len, -1, reply_buf, reply_cap, NULL);
}

/* --- Public GUI client API (routed over Ring-3 desktop IPC) --- */

int ciel_gui_open(const char *title, unsigned width, unsigned height)
{
    if (!title || !dipc_valid_ptr(title) || !*title)
        return -1;
    char buf[64];
    size_t len = 0;
    while (len + 1 < sizeof(buf) && title[len]) {
        buf[len] = title[len];
        len++;
    }
    buf[len] = 0;
    int h = dipc_call(CIEL_DIPC_OPEN, 0, width, height, 0, buf, (uint32_t)(len + 1), NULL, 0);
    if (h >= 0)
        dipc_track_handle(h);
    return h;
}

int ciel_gui_close(int handle)
{
    if (!dipc_has_handle(handle))
        return -1;
    int r = dipc_call(CIEL_DIPC_CLOSE, handle, 0, 0, 0, NULL, 0, NULL, 0);
    dipc_untrack_handle(handle);
    return r;
}

int ciel_gui_resize(int handle, unsigned width, unsigned height)
{
    int idx = dipc_find_handle(handle);
    if (idx < 0)
        return -1;
    dipc_invalidate_size(handle);
    if (dipc_sync_shm() < 0)
        return -1;
    int r = dipc_call(CIEL_DIPC_RESIZE, handle, width, height, 0, NULL, 0, NULL, 0);
    if (r == 0)
        dipc_handle_configured[idx] = 0;
    return r;
}

int ciel_gui_surface_size(int handle, ciel_gui_size_t *size)
{
    int idx = dipc_find_handle(handle);
    if (!size || !dipc_valid_ptr(size) || idx < 0)
        return -1;
    if (dipc_fd >= 0)
        (void)dipc_pump_nonblock();
    if (dipc_handle_sz_valid[idx]) {
        size->width = dipc_handle_w[idx];
        size->height = dipc_handle_h[idx];
        return 0;
    }
    int r = dipc_call(CIEL_DIPC_SURFACE_SIZE, handle, 0, 0, 0, NULL, 0, size, sizeof(*size));
    if (r == 0)
        dipc_cache_size(handle, size->width, size->height);
    return r;
}

int ciel_gui_surface_config(int handle, unsigned width, unsigned height)
{
    int idx = dipc_find_handle(handle);
    if (idx < 0)
        return -1;
    if (dipc_sync_shm() < 0)
        return -1;
    int r = dipc_call(CIEL_DIPC_SURFACE_CONFIG, handle, width, height, 0, NULL, 0, NULL, 0);
    if (r == 0) {
        dipc_handle_sw[idx] = width;
        dipc_handle_sh[idx] = height;
        dipc_handle_configured[idx] = 1;
    }
    return r;
}

int ciel_gui_surface_tile(int handle, unsigned x, unsigned y,
                           unsigned width, unsigned height,
                           const uint32_t *pixels)
{
    int idx = dipc_find_handle(handle);
    if (!pixels || !dipc_valid_ptr(pixels) || !width || !height || idx < 0 ||
        width > CIEL_GUI_TILE_MAX_WIDTH || height > CIEL_GUI_TILE_MAX_HEIGHT)
        return -1;
    int can_async = !dipc_strict_budget && dipc_handle_configured[idx];
    if (dipc_handle_configured[idx] &&
        (x > dipc_handle_sw[idx] || y > dipc_handle_sh[idx] ||
         width > dipc_handle_sw[idx] - x || height > dipc_handle_sh[idx] - y))
        return -1;
    if (!dipc_ensure())
        return -1;
    size_t row_bytes = (size_t)width * sizeof(uint32_t);
    uint32_t cap = dipc_shm_size ? dipc_shm_size : CIEL_DIPC_SHM_SIZE;
    if (row_bytes > CIEL_DIPC_SLOT_SIZE || row_bytes > cap)
        return -1;
    unsigned max_rows = (unsigned)(CIEL_DIPC_SLOT_SIZE / row_bytes);
    if (!max_rows)
        return -1;
    unsigned done = 0;
    while (done < height) {
        unsigned rows = height - done;
        if (rows > max_rows)
            rows = max_rows;
        uint32_t bytes = (uint32_t)((size_t)rows * row_bytes);
        uint32_t aligned = (bytes + 3u) & ~3u;
        if (dipc_shm_off + aligned > cap) {
            /* Drain prior async tiles before reusing offset 0. */
            if (dipc_sync_shm() < 0)
                return -1;
        }
        uint32_t off = dipc_shm_off;
        memcpy((uint8_t *)dipc_shm + off, pixels + (size_t)done * width, bytes);
        ciel_gui_tile_t tile = { (uint32_t)handle, x, y + done, width, rows, 0 };
        int r;
        if (can_async && off + aligned + aligned <= cap) {
            r = dipc_send_noreply(CIEL_DIPC_SURFACE_TILE, handle, 0, 0, off,
                                  &tile, sizeof(tile));
            dipc_shm_off = off + aligned;
        } else {
            r = dipc_call_fd(CIEL_DIPC_SURFACE_TILE, handle, 0, 0, off,
                             &tile, sizeof(tile), -1, NULL, 0, NULL);
            dipc_shm_off = 0;
        }
        if (r < 0)
            return r;
        done += rows;
    }
    return 0;
}

int ciel_gui_surface_update(int handle, unsigned commit)
{
    int idx = dipc_find_handle(handle);
    if (idx < 0 || commit > CIEL_FRAME_COMMIT_SCALED)
        return -1;
    if (commit == CIEL_FRAME_BEGIN) {
        if (dipc_handle_updating[idx])
            return -1;
        if (!dipc_ensure())
            return -1;
        dipc_handle_updating[idx] = 1;
        return dipc_send_noreply(CIEL_DIPC_SURFACE_UPDATE, handle, commit, 0, 0, NULL, 0);
    }
    if (!dipc_handle_updating[idx])
        return -1;
    dipc_handle_updating[idx] = 0;
    if (commit == CIEL_FRAME_CANCEL || dipc_strict_budget) {
        dipc_shm_off = 0;
        return dipc_call(CIEL_DIPC_SURFACE_UPDATE, handle, commit, 0, 0, NULL, 0, NULL, 0);
    }
    if (!dipc_ensure())
        return -1;
    return dipc_send_noreply(CIEL_DIPC_SURFACE_UPDATE, handle, commit, 0, 0, NULL, 0);
}

int ciel_gui_present(int handle, const char *cells, unsigned columns, unsigned rows)
{
    if (!cells || !dipc_valid_ptr(cells) || !dipc_has_handle(handle) ||
        !columns || !rows || columns > CIEL_GUI_COLS || rows > CIEL_GUI_ROWS)
        return -1;
    if (!dipc_ensure() || dipc_sync_shm() < 0)
        return -1;
    size_t n = (size_t)columns * rows;
    if (n > CIEL_DIPC_SHM_SIZE)
        return -1;
    memcpy(dipc_shm, cells, n);
    return dipc_call_fd(CIEL_DIPC_PRESENT, handle, columns, rows, 0, NULL, 0, -1, NULL, 0, NULL);
}

int ciel_gui_cells(int handle, const char *cells, const unsigned char *colors,
                   unsigned columns, unsigned rows)
{
    if (!cells || !dipc_valid_ptr(cells) || (colors && !dipc_valid_ptr(colors)) ||
        !dipc_has_handle(handle) ||
        !columns || !rows || columns > CIEL_GUI_COLS || rows > CIEL_GUI_ROWS)
        return -1;
    if (!dipc_ensure() || dipc_sync_shm() < 0)
        return -1;
    size_t n = (size_t)columns * rows;
    size_t need = colors ? n * 2 : n;
    if (need > CIEL_DIPC_SHM_SIZE)
        return -1;
    memcpy(dipc_shm, cells, n);
    if (colors)
        memcpy((uint8_t *)dipc_shm + n, colors, n);
    return dipc_call_fd(CIEL_DIPC_PRESENT, handle, columns, rows, colors ? 1u : 0u,
                        NULL, 0, -1, NULL, 0, NULL);
}

int ciel_gui_blit(int handle, const uint32_t *pixels, unsigned width, unsigned height)
{
    if (!pixels || !dipc_valid_ptr(pixels) || !dipc_has_handle(handle) ||
        !width || !height || width > CIEL_GUI_IMAGE_WIDTH || height > CIEL_GUI_IMAGE_HEIGHT)
        return -1;
    if (!dipc_ensure() || dipc_sync_shm() < 0)
        return -1;
    size_t bytes = (size_t)width * height * sizeof(uint32_t);
    if (bytes <= CIEL_DIPC_SHM_SIZE) {
        memcpy(dipc_shm, pixels, bytes);
        return dipc_call_fd(CIEL_DIPC_BLIT, handle, width, height, 0, NULL, 0, -1, NULL, 0, NULL);
    }
    int tfd = ciel_shared_create((unsigned)bytes);
    if (tfd < 0)
        return -1;
    void *tmap = ciel_shared_map(tfd, CIEL_MAP_READ | CIEL_MAP_WRITE);
    if (!tmap) {
        ciel_close(tfd);
        return -1;
    }
    memcpy(tmap, pixels, bytes);
    ciel_shared_unmap(tmap);
    int r = dipc_call_fd(CIEL_DIPC_BLIT, handle, width, height, 0, NULL, 0, tfd, NULL, 0, NULL);
    ciel_close(tfd);
    return r;
}

int ciel_gui_event(int handle, ciel_gui_event_t *event)
{
    if (!event || !dipc_valid_ptr(event) || !dipc_has_handle(handle))
        return -1;
    if (dipc_fd >= 0 && dipc_pump_nonblock() < 0)
        return -1;
    if (dipc_pop_event(handle, event))
        return 1;
    if (!dipc_ensure())
        return -1;
    for (;;) {
        if (dipc_pump_nonblock() < 0)
            return -1;
        if (dipc_pop_event(handle, event))
            return 1;
        ciel_wait_item_t w = { .kind = CIEL_WAIT_FD, .handle = dipc_fd, .events = CIEL_READABLE };
        int wr = raw_wait_many(&w, 1, -1);
        if (wr < 0)
            return -1;
        if ((w.ready & CIEL_HANGUP) && !(w.ready & CIEL_READABLE)) {
            dipc_disconnect();
            return -1;
        }
    }
}

int ciel_gui_theme(ciel_gui_theme_t *theme)
{
    if (!theme)
        return -1;
    return dipc_call(CIEL_DIPC_THEME, 0, sizeof(*theme), 0, 0, NULL, 0, theme, sizeof(*theme));
}

int ciel_gui_hover(int handle, unsigned height)
{
    return dipc_call(CIEL_DIPC_HOVER, handle, height, 0, 0, NULL, 0, NULL, 0);
}

int ciel_gui_timer(int handle, unsigned interval_ms)
{
    return dipc_call(CIEL_DIPC_TIMER, handle, interval_ms, 0, 0, NULL, 0, NULL, 0);
}

int ciel_gui_tray(const ciel_tray_item_t *item)
{
    if (!item)
        return -1;
    return dipc_call(CIEL_DIPC_TRAY, 0, 0, 0, 0, item, sizeof(*item), NULL, 0);
}

static int dipc_drag(int handle, unsigned op, unsigned ticket, void *data, unsigned bytes, int copy_in, int copy_out)
{
    if (!dipc_ensure() || dipc_sync_shm() < 0)
        return -1;
    if (bytes > CIEL_DIPC_SHM_SIZE)
        return CIEL_ERR_INVALID;
    if (copy_in && data && bytes)
        memcpy(dipc_shm, data, bytes);
    ciel_drag_request_t req = { ticket, 0, bytes };
    int r = dipc_call_fd(CIEL_DIPC_DRAG, handle, op, 0, 0, &req, sizeof(req), -1, NULL, 0, NULL);
    if (r >= 0 && copy_out && data && bytes) {
        unsigned n = (unsigned)r < bytes ? (unsigned)r : bytes;
        memcpy(data, dipc_shm, n);
    }
    return r;
}

int ciel_gui_drop_target(int handle, unsigned kinds)
{
    return dipc_drag(handle, CIEL_DRAG_TARGET, 0, NULL, kinds, 0, 0);
}

int ciel_gui_drag_files(int handle, const char *paths, unsigned bytes)
{
    return dipc_drag(handle, CIEL_DRAG_FILES, 0, (void *)paths, bytes, 1, 0);
}

int ciel_gui_drag_export(int handle)
{
    return dipc_drag(handle, CIEL_DRAG_EXPORT, 0, NULL, 0, 0, 0);
}

int ciel_gui_drop_read(int handle, unsigned ticket, char *paths, unsigned capacity)
{
    return dipc_drag(handle, CIEL_DRAG_READ, ticket, paths, capacity, 0, 1);
}

int ciel_gui_drop_folder(int handle, unsigned ticket, const char *directory)
{
    if (!directory)
        return -1;
    unsigned len = 0;
    while (len < CIEL_PATH_MAX && directory[len])
        len++;
    return dipc_drag(handle, CIEL_DRAG_FOLDER, ticket, (void *)directory, len + 1, 1, 0);
}

int ciel_gui_drag_cancel(int handle, unsigned ticket)
{
    return dipc_drag(handle, CIEL_DRAG_CANCEL, ticket, NULL, 0, 0, 0);
}

/* --- Desktop ioctl interception --- */

int ciel_dipc_ioctl(int fd, unsigned request, unsigned value, int *result)
{
    if (fd != 0)
        return 0;

    switch (request) {
    case CIEL_IOCTL_TRAY:
        *result = ciel_gui_tray((const ciel_tray_item_t *)(uintptr_t)value);
        return 1;
    case CIEL_IOCTL_WINDOW_TYPE: {
        const ciel_window_type_t *req = (const ciel_window_type_t *)(uintptr_t)value;
        if (req)
            dipc_invalidate_size(req->handle);
        *result = req ? dipc_call(CIEL_DIPC_WINDOW_TYPE, req->handle, 0, 0, 0, req, sizeof(*req), NULL, 0) : -1;
        return 1;
    }
    case CIEL_IOCTL_WINDOW_DIALOG: {
        const char *icon = (const char *)(uintptr_t)value;
        char buf[CIEL_ICON_KEY_MAX];
        size_t len = 0;
        if (icon) {
            while (len + 1 < sizeof(buf) && icon[len]) {
                buf[len] = icon[len];
                len++;
            }
        }
        buf[len] = 0;
        *result = dipc_call(CIEL_DIPC_WINDOW_DIALOG, 0, 0, 0, 0, buf, (uint32_t)(len + 1), NULL, 0);
        return 1;
    }
    case CIEL_IOCTL_WINDOW_CONFIRM_CLOSE:
        *result = dipc_call(CIEL_DIPC_WINDOW_CONFIRM_CLOSE, (int32_t)value, 0, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_WINDOW_KEY_EDGES:
        *result = dipc_call(CIEL_DIPC_WINDOW_KEY_EDGES, (int32_t)value, 0, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_REQUEST_FRAME:
        if (!dipc_has_handle((int)value) || !dipc_ensure())
            *result = -1;
        else
            *result = dipc_send_noreply(CIEL_DIPC_REQUEST_FRAME, (int32_t)value, 0, 0, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_FRAME_STATS:
        *result = value ? dipc_call(CIEL_DIPC_FRAME_STATS, 0, 0, 0, 0, NULL, 0,
                                    (void *)(uintptr_t)value, sizeof(ciel_frame_stats_t)) : -1;
        return 1;
    case CIEL_IOCTL_THEME_GET:
        *result = dipc_call(CIEL_DIPC_THEME_GET, 0, 0, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_THEME_SET:
        *result = dipc_call(CIEL_DIPC_THEME_SET, 0, value, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_THEME_PREVIEW: {
        ciel_theme_preview_t *p = (ciel_theme_preview_t *)(uintptr_t)value;
        *result = p ? dipc_call(CIEL_DIPC_THEME_PREVIEW, 0, p->preset, 0, 0, NULL, 0, p, sizeof(*p)) : -1;
        return 1;
    }
    case CIEL_IOCTL_WALLPAPER_GET:
        *result = dipc_call(CIEL_DIPC_WALLPAPER_GET, 0, 0, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_WALLPAPER:
        *result = dipc_call(CIEL_DIPC_WALLPAPER_SET, 0, value, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_WALLPAPER_IMAGE: {
        const ciel_wallpaper_t *wp = (const ciel_wallpaper_t *)(uintptr_t)value;
        if (!wp || !wp->width || wp->width > CIEL_GUI_IMAGE_WIDTH ||
            !wp->height || wp->height > CIEL_GUI_IMAGE_HEIGHT || !dipc_ensure()) {
            *result = -1;
            return 1;
        }
        size_t need = sizeof(*wp) + (size_t)wp->width * wp->height * 4u;
        int tfd = ciel_shared_create((unsigned)need);
        if (tfd < 0) { *result = CIEL_ERR_NO_MEMORY; return 1; }
        void *tmap = ciel_shared_map(tfd, CIEL_MAP_READ | CIEL_MAP_WRITE);
        if (!tmap) { ciel_close(tfd); *result = CIEL_ERR_NO_MEMORY; return 1; }
        memcpy(tmap, wp, need);
        ciel_shared_unmap(tmap);
        *result = dipc_call_fd(CIEL_DIPC_WALLPAPER_IMAGE, 0, 0, 0, 0, NULL, 0, tfd, NULL, 0, NULL);
        ciel_close(tfd);
        return 1;
    }
    case CIEL_IOCTL_SHELL_GET:
        *result = dipc_call(CIEL_DIPC_SHELL_GET, 0, 0, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_SHELL_SET:
        *result = dipc_call(CIEL_DIPC_SHELL_SET, 0, value, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_UX_GET:
        *result = dipc_call(CIEL_DIPC_UX_GET, 0, 0, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_UX_SET:
        *result = dipc_call(CIEL_DIPC_UX_SET, 0, value, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_TASKBAR_GET:
        *result = value ? dipc_call(CIEL_DIPC_TASKBAR_GET, 0, 0, 0, 0, NULL, 0,
                                    (void *)(uintptr_t)value, sizeof(ciel_taskbar_layout_t)) : -1;
        return 1;
    case CIEL_IOCTL_TASKBAR_SET:
        *result = value ? dipc_call(CIEL_DIPC_TASKBAR_SET, 0, 0, 0, 0,
                                    (const void *)(uintptr_t)value, sizeof(ciel_taskbar_layout_t), NULL, 0) : -1;
        return 1;
    case CIEL_IOCTL_IDLE_GET:
        *result = value ? dipc_call(CIEL_DIPC_IDLE_GET, 0, 0, 0, 0, NULL, 0,
                                    (void *)(uintptr_t)value, sizeof(ciel_idle_t)) : -1;
        return 1;
    case CIEL_IOCTL_IDLE_SET:
        *result = value ? dipc_call(CIEL_DIPC_IDLE_SET, 0, 0, 0, 0,
                                    (const void *)(uintptr_t)value, sizeof(ciel_idle_t), NULL, 0) : -1;
        return 1;
    case CIEL_IOCTL_IDLE_PREVIEW:
        *result = dipc_call(CIEL_DIPC_IDLE_PREVIEW, 0, value, 0, 0, NULL, 0, NULL, 0);
        return 1;
    case CIEL_IOCTL_DISPLAY_MODE: {
        ciel_display_mode_t mode = { (uint16_t)(value >> 16), (uint16_t)(value & 0xffffu), 32, 0 };
        *result = dipc_call(CIEL_DIPC_DISPLAY_APPLY, 0, 0, 0, 0, &mode, sizeof(mode), NULL, 0);
        return 1;
    }
    case CIEL_IOCTL_DISPLAY_APPLY:
        *result = value ? dipc_call(CIEL_DIPC_DISPLAY_APPLY, 0, 0, 0, 0,
                                    (const void *)(uintptr_t)value, sizeof(ciel_display_mode_t), NULL, 0) : -1;
        return 1;
    case CIEL_IOCTL_DISPLAY_OPTS_SET:
        *result = value ? dipc_call(CIEL_DIPC_DISPLAY_OPTS_SET, 0, 0, 0, 0,
                                    (const void *)(uintptr_t)value, sizeof(ciel_display_opts_t),
                                    (void *)(uintptr_t)value, sizeof(ciel_display_opts_t)) : -1;
        return 1;
    default:
        return 0;
    }
}

/* --- Multiplexed wait support for CIEL_WAIT_WINDOW over dipc_fd --- */

int ciel_dipc_wait_many(ciel_wait_item_t *items, unsigned count, int timeout_ms)
{
    int has_window = 0;
    for (unsigned i = 0; i < count; i++) {
        if (items[i].kind == CIEL_WAIT_WINDOW) {
            has_window = 1;
            break;
        }
    }
    if (!has_window)
        return raw_wait_many(items, count, timeout_ms);

    if (dipc_fd < 0 && !dipc_ensure()) {
        for (unsigned i = 0; i < count; i++)
            items[i].ready = (items[i].kind == CIEL_WAIT_WINDOW) ? CIEL_HANGUP : 0;
        return 1;
    }

    if (count > 32)
        return raw_wait_many(items, count, timeout_ms);

    for (;;) {
        int dead = (dipc_pump_nonblock() < 0);
        unsigned ready_wins = 0;
        for (unsigned i = 0; i < count; i++) {
            items[i].ready = 0;
            if (items[i].kind == CIEL_WAIT_WINDOW) {
                if (dipc_has_event(items[i].handle)) {
                    items[i].ready = CIEL_EVENT;
                    ready_wins++;
                } else if (dead) {
                    items[i].ready = CIEL_HANGUP;
                    ready_wins++;
                }
            }
        }

        ciel_wait_item_t translated[33];
        int map[33];
        unsigned n = 0;
        int dipc_slot = -1;
        for (unsigned i = 0; i < count; i++) {
            if (items[i].kind == CIEL_WAIT_WINDOW)
                continue;
            translated[n] = items[i];
            translated[n].ready = 0;
            map[n] = (int)i;
            n++;
        }
        if (!ready_wins && !dead) {
            dipc_slot = (int)n;
            translated[n] = (ciel_wait_item_t){
                .kind = CIEL_WAIT_FD,
                .handle = dipc_fd,
                .events = CIEL_READABLE,
                .ready = 0,
            };
            map[n] = -1;
            n++;
        }

        int wait_to = ready_wins ? 0 : timeout_ms;
        int r = n ? raw_wait_many(translated, n, wait_to) : 0;
        if (r < 0 && !ready_wins)
            return r;

        int total = (int)ready_wins;
        for (unsigned i = 0; i < n; i++) {
            if (map[i] >= 0 && translated[i].ready) {
                items[map[i]].ready = translated[i].ready;
                total++;
            }
        }

        if (ready_wins || total > 0 || wait_to == 0)
            return total;

        if (dipc_slot >= 0 && translated[dipc_slot].ready) {
            int p = dipc_pump_nonblock();
            int hit = 0;
            for (unsigned i = 0; i < count; i++) {
                if (items[i].kind != CIEL_WAIT_WINDOW)
                    continue;
                if (dipc_has_event(items[i].handle)) {
                    items[i].ready = CIEL_EVENT;
                    hit++;
                } else if (p < 0 || (translated[dipc_slot].ready & CIEL_HANGUP)) {
                    items[i].ready = CIEL_HANGUP;
                    hit++;
                }
            }
            if (hit > 0)
                return hit;
            /* Event belonged to another handle; if infinite wait, keep waiting. */
            if (timeout_ms < 0)
                continue;
            return 0;
        }
        return 0;
    }
}
