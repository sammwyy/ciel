#include <arch/platform.h>
#include <ciel/compositor.h>
#include <ciel/desktop_shell.h>
#include <ciel/gfx/graphics.h>
#include <ciel/mm/heap.h>
#include <ciel/mm/memory.h>
#include <ciel/proc/process.h>
#include <ciel/lib/string.h>
#include <ciel/user_window.h>
#include "internal.h"
#include "tiles.h"

#define GUI_QUEUE 64

typedef struct gui_client {
    struct gui_client *next;
    uint32_t pid;
    int handle;
    window_t *window;
    char icon[CIEL_ICON_KEY_MAX];
    char cells[CIEL_GUI_TEXT_SIZE];
    uint8_t *colors;
    size_t columns, rows;
    ciel_gui_event_t events[GUI_QUEUE];
    unsigned head, tail;

    uint32_t *pixels;
    uint32_t pixel_width, pixel_height;
    tile_surface_t *surface, *previous;
    uint32_t surface_width, surface_height;
    bool surface_updating, frame_requested, preview, scaled;
    uint32_t paint_start;
    uint32_t timer_interval;
    unsigned hover_height;
    bool hovering, hover_pending, focused, dialog, confirm_close, theme_changed;
    bool key_edges;
    key_event_t held[8];
    uint64_t next_timer;
} gui_client_t;

/* Allocated when a process opens its window: idle processes and text-mode
 * boots pay nothing for cells, events or optional terminal attributes. */
static gui_client_t *clients;
static bool available;

static gui_client_t *lookup(uint32_t pid, int handle)
{
    for (gui_client_t *c = clients; c; c = c->next)
        if (c->pid == pid && c->handle == handle)
            return c;
    return NULL;
}

/* Process-level notifications follow the lowest live handle. */
static gui_client_t *client_for(uint32_t pid)
{
    gui_client_t *first = NULL;
    for (gui_client_t *c = clients; c; c = c->next) {
        if (c->pid != pid)
            continue;
        if (!first || (c->window && !first->window) ||
            ((c->window == NULL) == (first->window == NULL) && c->handle < first->handle))
            first = c;
    }
    return first;
}

uint32_t desktop_user_window_pid(const struct window *window)
{
    for (gui_client_t *c = clients; window && c; c = c->next)
        if (c->window == window)
            return c->pid;
    return 0;
}

static void enqueue(gui_client_t *client, ciel_gui_event_t event)
{
    if ((event.type == CIEL_GUI_HOVER || event.type == CIEL_GUI_RESIZE) &&
        client->head != client->tail) {
        unsigned last = (client->tail + GUI_QUEUE - 1) % GUI_QUEUE;
        if (client->events[last].type == event.type) {
            client->events[last] = event;
            return;
        }
    }
    if (event.type == CIEL_GUI_TIMER || event.type == CIEL_GUI_HANDLERS_CHANGED ||
        event.type == CIEL_GUI_CLOSE_REQUEST ||
        event.type == CIEL_GUI_OUTPUT) {
        for (unsigned i = client->head; i != client->tail;
             i = (i + 1) % GUI_QUEUE)
            if (client->events[i].type == event.type)
                return;
    }
    if (event.type == CIEL_GUI_MOUSE && !event.code &&
        !(event.mods >> 8) && !(int32_t)event.ch &&
        client->head != client->tail) {
        unsigned last = (client->tail + GUI_QUEUE - 1) % GUI_QUEUE;
        if (client->events[last].type == CIEL_GUI_MOUSE &&
            !client->events[last].code &&
            !(client->events[last].mods >> 8)) {
            client->events[last] = event;
            return;
        }
    }
    unsigned next = (client->tail + 1) % GUI_QUEUE;
    if (next == client->head) {
        if (event.type == CIEL_GUI_HOVER || event.type == CIEL_GUI_TIMER ||
            event.type == CIEL_GUI_HANDLERS_CHANGED ||
            (event.type == CIEL_GUI_MOUSE && !event.code &&
             !(event.mods >> 8)))
            return;
        client->head = (client->head + 1) % GUI_QUEUE;
    }
    client->events[client->tail] = event;
    client->tail = next;
    if (event.type == CIEL_GUI_HOVER)
        client->hover_pending = true;
    else
        process_gui_wake(client->pid);
}

int desktop_user_tray(uint32_t pid, const ciel_tray_item_t *item)
{
    gui_client_t *c = lookup(pid, item->handle);
    if (!c || !c->window)
        return -1;
    if (item->flags == CIEL_TRAY_REMOVE)
        return shell_tray_register(c->window, NULL);
    uint32_t sample;
    if (item->flags > CIEL_TRAY_NOTIFY || item->icon[sizeof(item->icon)-1] ||
        item->tooltip[sizeof(item->tooltip)-1] || item->command[sizeof(item->command)-1] ||
        *item->icon == '@' ||
        (*item->icon && !icon_render(item->icon, 1, &sample)))
        return -1;
    return shell_tray_register(c->window, item);
}

void desktop_tray_activate(window_t *w, unsigned flags, int x, int y, unsigned button)
{
    if (button == MOUSE_LEFT && !(flags & CIEL_TRAY_NOTIFY)) {
        w->desktop_hidden = false;
        wm_focus(w);
        if ((flags & CIEL_TRAY_ANCHOR) && !w->maximized)
            wm_move(w, CLAMP(x - w->frame.w, 0, gfx_width() - w->frame.w),
                    MAX(0, y - w->frame.h));
    }
    enqueue(w->priv, (ciel_gui_event_t){.type=CIEL_GUI_TRAY, .code=button, .x=x, .y=y});
}

int desktop_user_drag(uint32_t pid, int handle, unsigned op, const ciel_drag_request_t *r)
{
    gui_client_t *client = lookup(pid, handle);
    return client && client->window ? wm_drag_request(client->window, op, r) : -1;
}

void wm_drag_notify(window_t *win, ciel_gui_event_t event)
{
    enqueue(win->priv, event);
}

int desktop_request_frame(uint32_t pid, int handle)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window)
        return -1;
    client->frame_requested = true;
    return 0;
}

int desktop_key_edges(uint32_t pid, int handle)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window)
        return -1;
    client->key_edges = true;
    client->focused = client->window == wm_focused();
    return 0;
}

uint64_t desktop_client_deadline(uint64_t frame)
{
    uint64_t next = ~(uint64_t)0;
    for (gui_client_t *c = clients; c; c = c->next) {
        if (!c->window)
            continue;
        if ((c->frame_requested || c->hover_pending) && !c->window->minimized)
            next = MIN(next, frame);
        if (c->timer_interval)
            next = MIN(next, c->next_timer);
    }
    return next;
}

void desktop_flush_hover(void)
{
    for (gui_client_t *c = clients; c; c = c->next) {
        if (c->hover_pending && c->window) {
            c->hover_pending = false;
            process_gui_wake(c->pid);
        }
    }
}

void desktop_frame_tick(uint32_t now)
{
    for (gui_client_t *c = clients; c; c = c->next) {
        if (!c->frame_requested || !c->window || c->window->minimized ||
            (c->tail + 1) % GUI_QUEUE == c->head)
            continue;
        c->frame_requested = false;
        unsigned j = c->head;
        while (j != c->tail && c->events[j].type != CIEL_GUI_FRAME)
            j = (j + 1) % GUI_QUEUE;
        if (j != c->tail)
            c->events[j].code = now;
        else
            enqueue(c, (ciel_gui_event_t){.type = CIEL_GUI_FRAME, .code = now});
    }
}

int desktop_user_window_hover(uint32_t pid, int handle, unsigned height)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window || height > CIEL_GUI_SURFACE_MAX_HEIGHT)
        return -1;
    client->hover_height = height;
    client->hovering = false;
    client->focused = client->window == wm_focused();
    return 0;
}

void desktop_pointer_target(window_t *window, int x, int y, bool pressed)
{
    for (gui_client_t *client = clients; client; client = client->next) {
        if (!client->hover_height || !client->window)
            continue;
        bool inside = window == client->window && (unsigned)y < client->hover_height;
        if (pressed && window != client->window && client->focused) {
            enqueue(client, (ciel_gui_event_t){ .type = CIEL_GUI_BLUR });
            client->focused = false;
        } else if (!pressed && (inside || client->hovering)) {
            enqueue(client, (ciel_gui_event_t){ .type = CIEL_GUI_HOVER,
                .x = inside ? x : -1, .y = inside ? y : -1 });
        }
        client->hovering = inside;
    }
}

void desktop_handlers_changed(void)
{
    for (gui_client_t *c = clients; c; c = c->next)
        if (c->window)
            enqueue(c, (ciel_gui_event_t){ .type = CIEL_GUI_HANDLERS_CHANGED });
}

static void user_draw(window_t *window, rect_t area)
{
    gui_client_t *client = window->priv;
    if (client->surface) {
        rect_t clip = gfx_clip_current();
        if (wm_resize_preview(window) || client->preview ||
            (client->scaled && (client->surface_width != (unsigned)area.w ||
                                client->surface_height != (unsigned)area.h))) {
            tiles_preview(client->previous ? client->previous : client->surface,
                          area, clip, gfx_info());
            gfx_mark_dirty(clip.x, clip.y, clip.w, clip.h);
            if (wm_resize_preview(window) && window == wm_top() &&
                !client->previous && !client->preview)
                gfx_preview_hint(area, RESIZE_GRIP);
            return;
        }
        if (client->previous || area.w > (int)client->surface_width ||
            area.h > (int)client->surface_height)
            gfx_fill_rect(area.x, area.y, area.w, area.h, COLOR_WINDOW_BG);
        tiles_draw(client->previous ? client->previous : client->surface, area, clip, gfx_info());
        gfx_mark_dirty(clip.x, clip.y, clip.w, clip.h);
        if (clip.w * clip.h > 16384 && gfx_can_accel() && window == wm_top())
            gfx_solid_hint(wm_solid_content(window));
        return;
    }
    gfx_fill_rect(area.x, area.y, area.w, area.h, COLOR_TERMINAL_BG);
    if (client->pixels)
        gfx_blit_image(rect_make(area.x + 8, area.y + 2 * FONT_H,
                                client->pixel_width, client->pixel_height),
                       client->pixels, client->pixel_width, client->pixel_height);
    rect_t clip = gfx_clip_current();
    for (size_t row = 0; row < client->rows && (int)(row + 1) * FONT_H <= area.h;
         row++) {
        int top = area.y + (int)row * FONT_H;
        if (top >= clip.y + clip.h || top + FONT_H <= clip.y)
            continue;
        char line[CIEL_GUI_COLS + 1];
        size_t columns = MIN(client->columns, (size_t)area.w / FONT_W);
        for (size_t col = 0; col < columns; col++) {
            unsigned char c = client->cells[row * client->columns + col];
            line[col] = (c >= 32 && c < 127) || c >= 160 ? c : ' ';
        }
        line[columns] = '\0';
        static const color_t palette[] = {
            0x162131, 0xd25959, 0x56ae83, 0xd89f46, 0x548ad4, 0xb076cc, 0x43b5bb, 0xcad7e4,
            0x778799, 0xff8585, 0x85e6aa, 0xffdd85, 0x91baff, 0xe8acff, 0x83deff, 0xffffff
        };
        const uint8_t *attr = client->colors ? client->colors + row * client->columns : NULL;
        for (unsigned col = 0; col < columns;) {
            unsigned end = col + 1;
            while (end < columns && (!attr || attr[end] == attr[col]))
                end++;
            char saved = line[end];
            line[end] = 0;
            unsigned a = attr ? attr[col] : 7;
            int x = area.x + col * FONT_W, y = area.y + row * FONT_H;
            if (a >> 4) {
                color_t bg = a == CIEL_CELL_SELECTION ? COLOR_SELECTION :
                             a == CIEL_CELL_CURSOR ? desktop_colors->cursor : palette[a >> 4];
                gfx_fill_rect(x, y, (end - col) * FONT_W, FONT_H, bg);
            }
            color_t fg = a == 7 ? COLOR_TERMINAL_TEXT : a == 10 ? desktop_colors->prompt :
                         a == 14 ? desktop_colors->cursor : a == CIEL_CELL_CURSOR ? COLOR_TERMINAL_BG :
                         a == CIEL_CELL_SELECTION ? COLOR_ACCENT_TEXT : palette[a & 15];
            gfx_text_mono(x, y, line + col, fg);
            line[end] = saved;
            col = end;
        }
    }
}

/* Only track presses actually routed to this window, never keys typed in
 * a shell popup, password prompt or another application. */
static void release_keys(gui_client_t *client)
{
    for (unsigned i = 0; i < ARRAY_SIZE(client->held); i++) {
        key_event_t *k = &client->held[i];
        if (k->code && !keyboard_held(k->scan, k->generation)) {
            enqueue(client, (ciel_gui_event_t){ .type = CIEL_GUI_KEY_RELEASE,
                .code = k->code, .ch = (uint8_t)k->ch, .mods = k->mods });
            k->code = 0;
        }
    }
}

static bool user_key(window_t *window, const key_event_t *key)
{
    gui_client_t *client = window->priv;
    if (client->key_edges) {
        release_keys(client);
        key_event_t *free = NULL;
        for (unsigned i = 0; i < ARRAY_SIZE(client->held); i++) {
            key_event_t *k = &client->held[i];
            if (!k->code)
                free = k;
            else if (k->scan == key->scan && k->generation == key->generation)
                return true;
        }
        if (!free)
            return true;
        *free = *key;
    }
    enqueue(client, (ciel_gui_event_t){
        .type = CIEL_GUI_KEY, .code = key->code, .ch = (uint8_t)key->ch,
        .mods = key->mods,
    });
    return true;
}

static bool user_mouse(window_t *window, const mouse_event_t *mouse, int x, int y)
{
    if (mouse->pressed & MOUSE_LEFT)
        wm_drag_press(window, mouse->x, mouse->y);
    if (mouse->pressed || mouse->released || mouse->wheel ||
        (mouse->moved && (mouse->buttons & MOUSE_LEFT)))
        enqueue(window->priv, (ciel_gui_event_t){
            .type = CIEL_GUI_MOUSE, .code = mouse->pressed,
            .mods = mouse->buttons | (mouse->released << 8) |
                    (mouse->pressed ? (unsigned)keyboard_mods() << 16 : 0),
            .ch = (uint32_t)mouse->wheel, .x = x, .y = y,
        });
    return true;
}

static void user_resize(window_t *window, rect_t area)
{
    gui_client_t *client = window->priv;
    client->preview = client->surface && ((unsigned)area.w != client->surface_width ||
                                        (unsigned)area.h != client->surface_height);
    enqueue(window->priv, (ciel_gui_event_t){
        .type = CIEL_GUI_RESIZE, .x = area.w / FONT_W,
        .y = area.h / FONT_H,
    });
}

static bool user_tick(window_t *window)
{
    gui_client_t *client = window->priv;
    if (client->hover_height || client->key_edges) {
        bool focused = wm_focused() == window;
        if (client->key_edges) {
            if (!focused)
                memset(client->held, 0, sizeof(client->held));
            else
                release_keys(client);
        }
        if (!focused && client->focused)
            enqueue(client, (ciel_gui_event_t){ .type = CIEL_GUI_BLUR });
        client->focused = focused;
    }
    uint64_t now = timer_ticks();
    wm_drag_tick(now);
    if (client->timer_interval && now >= client->next_timer) {
        client->next_timer = now + client->timer_interval;
        enqueue(client, (ciel_gui_event_t){ .type = CIEL_GUI_TIMER });
    }
    return false;
}

static void user_close(window_t *window)
{
    gui_client_t *client = window->priv;
    shell_tray_register(window, NULL);
    client->window = NULL;
    kfree(client->colors);
    client->colors = NULL;
    kfree(client->pixels);
    client->pixels = NULL;
    tiles_free(client->surface);
    tiles_free(client->previous);
    client->surface = client->previous = NULL;
    wm_account_graphics(client->pid);
    client->head = client->tail = 0;
    enqueue(client, (ciel_gui_event_t){ .type = CIEL_GUI_CLOSE });
}

static const app_class_t user_class = {
    .name = "Userspace window", .on_draw = user_draw,
    .on_key = user_key, .on_mouse = user_mouse,
    .on_resize = user_resize, .on_close = user_close, .on_tick = user_tick,
};

int desktop_confirm_close(uint32_t pid, int handle)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window)
        return -1;
    client->confirm_close = true;
    return 0;
}

/* Only interactive close gestures are cancellable. Explicit GUI close
 * and process teardown continue to release the surface directly. */
void wm_request_close(window_t *win)
{
    gui_client_t *client = win && win->cls == &user_class ? win->priv : NULL;
    if (!client || !client->confirm_close) {
        wm_close(win);
        return;
    }
    wm_focus(win);
    enqueue(client, (ciel_gui_event_t){.type = CIEL_GUI_CLOSE_REQUEST});
}

bool wm_tiled_client(const window_t *win)
{
    return win->cls == &user_class && ((const gui_client_t *)win->priv)->surface;
}

rect_t wm_solid_content(window_t *win)
{
    if (win->cls != &user_class)
        return (rect_t){0};
    const gui_client_t *client = win->priv;
    if (!client->surface || client->previous || client->preview)
        return (rect_t){0};
    rect_t area = wm_client_rect(win);
    rect_t solid = tiles_solid_area(client->surface);
    solid.x += area.x;
    solid.y += area.y;
    if (win->type == CIEL_WIN_NORMAL)
        area.h -= RESIZE_GRIP;
    return rect_intersect(area, solid);
}

void desktop_user_window_init(void)
{
    available = true;
}

bool desktop_available(void)
{
    return available;
}

bool desktop_activate(uint32_t pid)
{
    gui_client_t *client = client_for(pid);
    if (!client)
        return true; /* Spawned but still creating the first window. */
    if (!client->window)
        return false;
    client->window->desktop_hidden = false;
    wm_focus(client->window);
    klog("[wm  ] activated window %d '%s'\n", client->window->id, client->window->title);
    return true;
}

int desktop_user_window_open(uint32_t pid, const char *title, int width, int height)
{
    if (!available || !pid ||
        width < WINDOW_MIN_W || width > (int)CIEL_GUI_SURFACE_MAX_WIDTH ||
        height < WINDOW_MIN_H || height > (int)CIEL_GUI_SURFACE_MAX_HEIGHT)
        return -1;
    if (process_graphics_room(pid) < sizeof(gui_client_t) + sizeof(window_t) ||
        pmm_free_bytes() < 160 * 1024)
        return CIEL_ERR_NO_MEMORY;
    gui_client_t *client = kcalloc(1, sizeof(*client));
    if (!client)
        return CIEL_ERR_NO_MEMORY;
    client->pid = pid;
    client->handle = 1;
    while (lookup(pid, client->handle))
        client->handle++;
    window_t *window = wm_open(&user_class, width, height, title, NULL);
    if (!window) {
        kfree(client);
        return CIEL_ERR_NO_MEMORY;
    }
    client->next = clients;
    clients = client;
    client->window = window;
    window->priv = client;
    window->awaiting_frame = true;
    const app_entry_t *app = catalog_find(process_app_id(pid));
    /* Leave the desktop shortcuts accessible beside a tool launcher.
     * Individual dialogs request their own placement after opening. */
    if (app && app->instance_by_argument && !window->below && gfx_width() >= 960) {
        window->frame.x = MIN(gfx_width() / 10, gfx_width() - window->frame.w);
        window->frame.y = MIN(gfx_height() / 10, wm_workspace().h - window->frame.h);
    }
    strlcpy(client->icon, app ? app->icon_name : "app", sizeof(client->icon));
    window->icon_name = client->icon;
    wm_account_graphics(pid);
    wm_invalidate(window);
    return client->handle;
}

int desktop_user_window_dialog(uint32_t pid, const char *icon)
{
    gui_client_t *client = client_for(pid);
    const char *id = process_app_id(pid);
    uint32_t sample;
    if (!client || !client->window || !id || !*id || *icon == '@' ||
        !icon_render(icon, 1, &sample))
        return -1;
    strlcpy(client->icon, icon, sizeof(client->icon));
    client->dialog = true;
    rect_t *r = &client->window->frame;
    rect_t space = wm_workspace();
    r->x = (space.w - r->w) / 2;
    r->y = (space.h - r->h) / 2;
    for (window_t *w = wm_bottom(); w; w = w->above) {
        if (w == client->window || w->minimized)
            continue;
        const char *owner = process_app_id(desktop_user_window_pid(w));
        if (owner && !strcmp(id, owner)) {
            r->x = CLAMP(w->frame.x + w->frame.w - 12, 0, space.w - r->w);
            r->y = CLAMP(w->frame.y + w->frame.h - r->h, 0, space.h - r->h);
            break;
        }
    }
    if (!client->window->awaiting_frame)
        wm_invalidate_all();
    return 0;
}

int desktop_user_window_type(uint32_t pid, const ciel_window_type_t *req)
{
    if (!req || req->type > CIEL_WIN_POPUP)
        return -1;
    gui_client_t *client = lookup(pid, req->handle);
    if (!client || !client->window)
        return -1;
    window_t *win = client->window;
    if (req->icon[0] && req->icon[0] != '@') {
        char name[CIEL_ICON_KEY_MAX];
        uint32_t sample;
        strlcpy(name, req->icon, sizeof(name));
        if (icon_render(name, 1, &sample))
            strlcpy(client->icon, name, sizeof(client->icon));
    }
    rect_t old = win->frame;
    rect_t old_client = wm_client_rect(win);
    wm_set_type(win, (uint8_t)req->type);
    rect_t space = wm_workspace();
    if (req->x >= 0 && req->y >= 0) {
        win->frame.x = CLAMP(req->x, 0, MAX(0, space.w - win->frame.w));
        win->frame.y = CLAMP(req->y, 0, MAX(0, space.h - win->frame.h));
    } else if (req->type == CIEL_WIN_DIALOG) {
        win->frame.x = MAX(0, (space.w - win->frame.w) / 2);
        win->frame.y = MAX(0, (space.h - win->frame.h) / 2);
    }
    rect_t new_client = wm_client_rect(win);
    if ((old_client.w != new_client.w || old_client.h != new_client.h) &&
        win->cls->on_resize && !win->awaiting_frame)
        win->cls->on_resize(win, new_client);
    if (!win->awaiting_frame) {
        wm_expose(old);
        wm_invalidate_all();
    }
    return 0;
}

int desktop_user_window_present(uint32_t pid, int handle, const char *cells,
                                size_t length, size_t columns, const uint8_t *colors)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window ||
        !columns || columns > CIEL_GUI_COLS ||
        !length || length > CIEL_GUI_TEXT_SIZE ||
        length % columns || length / columns > CIEL_GUI_ROWS)
        return -1;
    window_t *win = client->window;
    bool full = win->awaiting_frame || client->columns != columns ||
                client->rows != length / columns || (!client->colors && colors);
    if (colors && !client->colors) {
        if (process_graphics_room(pid) < CIEL_GUI_TEXT_SIZE || pmm_free_bytes() < 160 * 1024 ||
            !(client->colors = kmalloc(CIEL_GUI_TEXT_SIZE)))
            return -1;
        wm_account_graphics(pid);
    }
    if (!win->retained) {
        win->retained = true;
        wm_drop_cache(win);
    }
    if (!full && !win->minimized) {
        rect_t area = wm_client_rect(win);
        for (size_t row = 0; row < client->rows; row++) {
            size_t start = row * columns, left = columns, right = 0;
            for (size_t col = 0; col < columns; col++) {
                size_t i = start + col;
                if (client->cells[i] == cells[i] &&
                    (!client->colors || client->colors[i] == (colors ? colors[i] : 7)))
                    continue;
                left = MIN(left, col);
                right = col + 1;
            }
            if (left < right)
                wm_expose(rect_intersect(area, rect_make(area.x + (int)left * FONT_W,
                          area.y + (int)row * FONT_H, (right - left) * FONT_W, FONT_H)));
        }
    }
    if (colors)
        memcpy(client->colors, colors, length);
    else if (client->colors)
        memset(client->colors, 7, length);
    memcpy(client->cells, cells, length);
    client->columns = columns;
    client->rows = length / columns;
    win->awaiting_frame = false;
    if (full)
        wm_invalidate(win);
    return 0;
}

void desktop_user_window_tool(uint32_t pid, ciel_task_info_t *info)
{
    gui_client_t *client = client_for(pid);
    if (client && client->window && client->dialog) {
        strlcpy(info->tool, client->window->title, sizeof(info->tool));
        strlcpy(info->icon, client->icon, sizeof(info->icon));
    }
}

static size_t client_bytes(const gui_client_t *client)
{
    size_t bytes = sizeof(*client);
    if (client->window)
        bytes += sizeof(window_t);
    if (client->colors)
        bytes += CIEL_GUI_TEXT_SIZE;
    if (client->pixels)
        bytes += client->pixel_width * client->pixel_height * sizeof(uint32_t);
    return bytes + tiles_bytes(client->surface) + tiles_bytes(client->previous);
}

/* Recount the owner's windows on the BSP after a change rather
 * than trying to undo individual tile charges on cancel or resize. */
void wm_account_graphics(unsigned pid)
{
    size_t bytes = 0;
    for (gui_client_t *c = clients; c; c = c->next) {
        if (c->pid == pid) {
            bytes += client_bytes(c);
            if (c->window)
                bytes += c->window->surface_words * sizeof(uint32_t);
        }
    }
    process_graphics_update(pid, bytes);
}

void desktop_user_window_memory(uint32_t pid, ciel_memory_info_t *info)
{
    info->graphics_kib = info->cache_kib = 0;
    for (gui_client_t *c = clients; c; c = c->next)
        if (c->pid == pid) {
            info->graphics_kib += (client_bytes(c) + 1023) / 1024;
            window_t *w = c->window;
            if (w)
                info->cache_kib += (w->surface_words * sizeof(uint32_t) + 1023) / 1024;
        }
}

int desktop_user_window_ready(uint32_t pid, int handle)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client)
        return -1;
    return client->head != client->tail || (client->window && client->theme_changed);
}

int desktop_user_window_next(uint32_t pid, int handle, ciel_gui_event_t *event)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client)
        return -1;
    if (process_activation_event(pid)) {
        *event = (ciel_gui_event_t){ .type = CIEL_GUI_ACTIVATE };
        return 1;
    }
    if (client->window && client->theme_changed) {
        client->theme_changed = false;
        *event = (ciel_gui_event_t){.type = CIEL_GUI_THEME_CHANGED};
        return 1;
    }
    if (client->head == client->tail)
        return 0;
    *event = client->events[client->head];
    client->head = (client->head + 1) % GUI_QUEUE;
    if (!client->window && event->type == CIEL_GUI_CLOSE)
        desktop_user_window_close(pid, handle);
    return 1;
}

int desktop_user_window_close(uint32_t pid, int handle)
{
    gui_client_t **link = &clients;
    while (*link && ((*link)->pid != pid || (*link)->handle != handle))
        link = &(*link)->next;
    gui_client_t *client = *link;
    if (!client)
        return -1;
    if (client->window)
        wm_close(client->window);
    kfree(client->pixels);
    *link = client->next;
    kfree(client);
    wm_account_graphics(pid);
    return 0;
}

void desktop_user_window_release(uint32_t pid)
{
    for (gui_client_t *c = clients, *next; c; c = next) {
        next = c->next;
        if (c->pid == pid)
            desktop_user_window_close(pid, c->handle);
    }
}

int desktop_user_window_size(uint32_t pid, int handle,
                             ciel_gui_size_t *size)
{
    gui_client_t *client = lookup(pid, handle);
    if (!size || !client || !client->window)
        return -1;
    rect_t area = wm_client_rect(client->window);
    bool preview = client->surface && wm_resize_preview(client->window);
    size->width = preview ? client->surface_width : (unsigned)area.w;
    size->height = preview ? client->surface_height : (unsigned)area.h;
    return 0;
}

int desktop_user_window_surface_config(uint32_t pid, int handle,
                                       uint32_t width, uint32_t height)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window ||
        !width || !height ||
        width > CIEL_GUI_SURFACE_MAX_WIDTH ||
        height > CIEL_GUI_SURFACE_MAX_HEIGHT)
        return -1;
    rect_t area = wm_client_rect(client->window);
    if (width > (uint32_t)area.w || height > (uint32_t)area.h)
        return -1;
    if (client->surface && client->surface_width == width &&
        client->surface_height == height)
        return 0;
    if (pmm_free_bytes() < GUI_SURFACE_RESERVE)
        return -1;
    tile_surface_t *replacement = tiles_create(width, height);
    if (!replacement)
        return -1;
    size_t reuse = client->previous ? tiles_bytes(client->surface) : 0;
    if (tiles_bytes(replacement) > process_graphics_room(pid) + reuse) {
        tiles_free(replacement);
        return -1;
    }
    /* During repeated resizes keep only the last published generation. */
    if (client->previous)
        tiles_free(client->surface);
    else
        client->previous = client->surface;
    client->surface = replacement;
    client->surface_width = width;
    client->surface_height = height;
    window_t *win = client->window;
    win->retained = true;
    wm_drop_cache(win);
    wm_account_graphics(pid);
    return 0;
}

int desktop_user_window_resize(uint32_t pid, int handle, unsigned width, unsigned height)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window || client->surface_updating)
        return -1;
    unsigned min_w = client->window->type == CIEL_WIN_POPUP ? 48u : WINDOW_MIN_W;
    unsigned min_h = client->window->type == CIEL_WIN_POPUP ? 24u : WINDOW_MIN_H;
    if (width < min_w || width > CIEL_GUI_SURFACE_MAX_WIDTH ||
        height < min_h || height > CIEL_GUI_SURFACE_MAX_HEIGHT)
        return -1;
    window_t *win = client->window;
    rect_t old = win->frame, space = wm_workspace();
    int w = MIN((int)width, space.w), h = MIN((int)height, space.h);
    win->frame = rect_make(CLAMP(old.x, 0, space.w - w), CLAMP(old.y, 0, space.h - h), w, h);
    rect_t area = wm_client_rect(win);
    /* Do not publish a new frame unless its backing store also fits. */
    if (client->surface && desktop_user_window_surface_config(pid, handle, area.w, area.h)) {
        win->frame = old;
        return -1;
    }
    win->maximized = false;
    win->restore_frame = win->frame;
    wm_expose_rect(old);
    wm_invalidate(win);
    user_resize(win, area);
    klog("[wm  ] resized window %d '%s' (%dx%d)\n", win->id, win->title, w, h);
    return 0;
}

static void publish(gui_client_t *client)
{
    window_t *w = client->window;
    if (wm_resize_preview(w))
        gfx_end_preview();
    rect_t area = wm_client_rect(w);
    bool scaled_draw = client->scaled &&
                       (client->surface_width != (unsigned)area.w ||
                        client->surface_height != (unsigned)area.h);
    bool full = w->awaiting_frame || client->previous || client->preview;
    if (client->scaled || (client->surface_width == (unsigned)area.w && client->surface_height == (unsigned)area.h))
        client->preview = false;
    unsigned changed = tiles_commit(client->surface, area,
                                    full || scaled_draw || w->minimized ? NULL : wm_expose);
    frame_stats.changed += changed;
    frame_stats.commits++;
    tiles_free(client->previous);
    client->previous = NULL;
    w->awaiting_frame = false;
    if (full || (scaled_draw && changed))
        wm_invalidate(w);
}

int desktop_user_window_surface_tile(uint32_t pid,
                                     const ciel_gui_tile_t *tile,
                                     const uint32_t *pixels)
{
    gui_client_t *client = tile ? lookup(pid, tile->handle) : NULL;
    if (!client || !client->window || !client->surface)
        return -1;
    size_t limit = tiles_bytes(client->surface) + process_graphics_room(pid);
    if (pmm_free_bytes() < GUI_SURFACE_RESERVE ||
        !tiles_put_limited(client->surface, tile, pixels, limit)) {
        if (!client->surface_updating)
            tiles_cancel(client->surface);
        wm_account_graphics(pid);
        return -1;
    }
    frame_stats.uploaded++;
    frame_stats.upload_bytes += tile->width * tile->height * sizeof(uint32_t);
    if (!client->surface_updating)
        publish(client);
    wm_account_graphics(pid);
    return 0;
}

int desktop_user_window_surface_update(uint32_t pid, int handle,
                                       uint32_t commit)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window || !client->surface ||
        commit > CIEL_FRAME_COMMIT_SCALED)
        return -1;
    if (commit == CIEL_FRAME_BEGIN) {
        if (client->surface_updating)
            return -1;
        client->surface_updating = true;
        client->paint_start = timer_ticks();
        return 0;
    }
    if (!client->surface_updating)
        return -1;
    client->surface_updating = false;
    if (commit == CIEL_FRAME_CANCEL) {
        frame_stats.cancelled++;
        tiles_cancel(client->surface);
    } else {
        client->scaled = (commit == CIEL_FRAME_COMMIT_SCALED);
        frame_stats.paint_ms += (uint32_t)timer_ticks() - client->paint_start;
        publish(client);
    }
    wm_account_graphics(pid);
    return 0;
}

static unsigned theme_preset;
static bool     theme_dark;

static void notify_theme_changed(void)
{
    desktop_colors = &desktop_palettes[theme_dark ? 1 : 0][theme_preset];
    wm_invalidate_all();
    /* Coalesce without consuming input queue slots or dropping keystrokes. */
    for (gui_client_t *c = clients; c; c = c->next)
        if (c->window) {
            c->theme_changed = true;
            process_gui_wake(c->pid);
        }
}

unsigned desktop_theme_id(void)
{
    return theme_preset;
}

bool desktop_dark_mode(void)
{
    return theme_dark;
}

void desktop_set_dark_mode(bool dark)
{
    if (theme_dark == dark)
        return;
    theme_dark = dark;
    notify_theme_changed();
}

void desktop_load_theme(unsigned preset, bool dark)
{
    theme_preset = preset < CIEL_THEME_COUNT ? preset : CIEL_THEME_SKY;
    theme_dark = dark;
    desktop_colors = &desktop_palettes[theme_dark ? 1 : 0][theme_preset];
}

int desktop_set_theme(uint32_t pid, unsigned preset)
{
    const char *id = process_app_id(pid);
    gui_client_t *owner = client_for(pid);
    if (!owner || !owner->window || !id || strcmp(id, "org.ciel.control_panel") ||
        preset >= CIEL_THEME_COUNT)
        return -1;
    if (preset == theme_preset)
        return 0;
    theme_preset = preset;
    notify_theme_changed();
    return 0;
}

void desktop_user_window_theme(ciel_gui_theme_t *theme)
{
    *theme = desktop_colors->ui;
}

int desktop_user_window_blit(uint32_t pid, int handle, const uint32_t *pixels,
                             uint32_t width, uint32_t height)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window || !width || !height ||
        width > CIEL_GUI_IMAGE_WIDTH || height > CIEL_GUI_IMAGE_HEIGHT)
        return -1;
    if (width != client->pixel_width || height != client->pixel_height) {
        size_t bytes = (size_t)width * height * sizeof(uint32_t);
        size_t prior = client->pixel_width * client->pixel_height * sizeof(uint32_t);
        if (bytes > process_graphics_room(pid) + prior || pmm_free_bytes() < bytes + 160 * 1024)
            return -1;
        uint32_t *replacement = kmalloc(bytes);
        if (!replacement)
            return -1;
        kfree(client->pixels);
        client->pixels = replacement;
        client->pixel_width = width;
        client->pixel_height = height;
        wm_account_graphics(pid);
    }
    memcpy(client->pixels, pixels, (size_t)width * height * sizeof(uint32_t));
    client->window->awaiting_frame = false;
    wm_invalidate(client->window);
    return 0;
}

int desktop_user_window_timer(uint32_t pid, int handle, uint32_t interval_ms)
{
    gui_client_t *client = lookup(pid, handle);
    if (!client || !client->window ||
        (interval_ms && (interval_ms < 16 || interval_ms > 1000)))
        return -1;
    client->timer_interval = interval_ms;
    client->next_timer = timer_ticks() + interval_ms;
    return 0;
}

void desktop_pty_ready(uint32_t pid)
{
    gui_client_t *client = client_for(pid);
    if (client && client->window)
        enqueue(client, (ciel_gui_event_t){ .type = CIEL_GUI_OUTPUT });
}

void desktop_user_window_child_exit(uint32_t pid, uint32_t child, int status)
{
    gui_client_t *client = client_for(pid);
    if (client && client->window)
        enqueue(client, (ciel_gui_event_t){
            .type = CIEL_GUI_CHILD_EXIT, .code = child, .x = status,
        });
}
