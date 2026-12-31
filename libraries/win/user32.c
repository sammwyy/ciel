#include <ciel/api.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include "bridge.h"
#include "raster.h"
#include "wide.h"

static const ciel_win_env_t *env;
int ciel_win_init(const ciel_win_env_t *runtime)
{
    env = runtime;
    return 0;
}

static int WINAPI MessageBoxA(unsigned parent, const char *text, const char *caption, unsigned flags)
{
    (void)parent; (void)flags;
    if (!caption || !*caption)
        caption = "Message";
    if (!text)
        text = "";
    enum { COLS = 44, ROWS = 8 };
    int handle = ciel_gui_open(caption, COLS * 8 + 4, ROWS * 16 + 22);
    if (handle < 0) {
        printf("%s: %s\n", caption, text);
        return 1;
    }
    char cells[ROWS * COLS];
    memset(cells, ' ', sizeof(cells));
    unsigned pos = COLS + 2;
    for (; *text && pos < COLS * (ROWS - 2); text++) {
        if (*text == '\n' || pos % COLS == COLS - 2)
            pos += COLS - pos % COLS + 2;
        if (*text != '\n' && *text != '\r')
            cells[pos++] = *text;
    }
    memcpy(cells + (ROWS - 2) * COLS + 19, "[ OK ]", 6);
    ciel_gui_event_t e;
    if (!ciel_gui_present(handle, cells, COLS, ROWS))
        while (ciel_gui_event(handle, &e) == 1 && e.type != CIEL_GUI_CLOSE &&
               e.type != CIEL_GUI_KEY && !(e.type == CIEL_GUI_MOUSE && e.code))
            ;
    ciel_gui_close(handle);
    return 1;
}

static int WINAPI MessageBoxW(unsigned parent, const wide_t *text, const wide_t *caption, unsigned flags)
{
    char body[1024] = "", title[128] = "";
    if ((text && !narrow(text, body, sizeof(body))) || (caption && !narrow(caption, title, sizeof(title))))
        return 0;
    return MessageBoxA(parent, body, title, flags);
}

/* The i386 PAINTSTRUCT is 64 bytes; only the client area is exposed. */
typedef struct { dc_t *dc; int erase; rect_t area; int restore, update; char reserved[32]; } paint_t;
typedef struct {
    unsigned id;
    int x, y, w, h, button;
    char text[80];
} control_t;
typedef struct {
    unsigned count;
    struct { unsigned id; char text[48]; } items[12];
} menu_t;

/* One window class and one top-level window, with lightweight child controls. */
typedef int (WINAPI *wndproc_t)(unsigned, unsigned, unsigned, int);
typedef struct { unsigned style; wndproc_t proc; } class_t;
typedef struct { unsigned hwnd, id, wparam; int lparam; unsigned time; int x, y; } msg_t;
static wndproc_t proc;
static int window = -1, quit, status;
static dc_t canvas;
static control_t *children;
static unsigned child_count, pressed, timer;
static menu_t *bar;
static int dirty;
static msg_t pending;
enum { CHILD = 0x10000, MAX_CHILDREN = 32 };

static int resize(void)
{
    ciel_gui_size_t size;
    if (ciel_gui_surface_size(window, &size))
        return 0;
    object_t *b = canvas.items[BITMAP];
    if (b && size.width == (unsigned)b->width && size.height == (unsigned)b->height)
        return 1;
    object_t *next = bitmap(size.width, size.height);
    if (!next || ciel_gui_surface_config(window, size.width, size.height)) {
        free(next);
        return 0;
    }
    free(b);
    next->selected = 1;
    canvas.items[BITMAP] = next;
    fill(&canvas, 0, 0, size.width, size.height, 0xffffff);
    return 1;
}

static int WINAPI GetClientRect(unsigned hwnd, rect_t *out)
{
    object_t *b = canvas.items[BITMAP];
    if (!out || !b || hwnd != (unsigned)window + 1)
        return 0;
    *out = (rect_t){0, 0, b->width, b->height};
    return 1;
}

static dc_t *WINAPI GetDC(unsigned hwnd)
{
    return window >= 0 && hwnd == (unsigned)window + 1 ? &canvas : NULL;
}

static int WINAPI ReleaseDC(unsigned hwnd, dc_t *dc)
{
    if (!dc || dc != GetDC(hwnd)) return 0;
    dc_t ui = {.transparent = 1};
    ui.items[BITMAP] = dc->items[BITMAP];
    for (unsigned i = 0; i < child_count; i++) {
        control_t *c = &children[i];
        if (c->button) {
            fill(&ui, c->x, c->y, c->w, c->h, 0x546071);
            fill(&ui, c->x+1, c->y+1, c->w-2, c->h-2, 0xe2e7ed);
        }
        label(&ui, c->x+4, c->y+(c->h-16)/2, c->text, strlen(c->text));
    }
    if (bar) {
        fill(&ui, 0, 0, ui.items[BITMAP]->width, 22, 0xe2e7ed);
        for (unsigned i = 0; i < bar->count; i++)
            label(&ui, i*96+5, 3, bar->items[i].text, strlen(bar->items[i].text));
    }
    return present(window, ui.items[BITMAP]);
}

static dc_t *WINAPI BeginPaint(unsigned hwnd, paint_t *paint)
{
    if (!paint) return NULL;
    *paint = (paint_t){.dc = GetDC(hwnd)};
    if (!GetClientRect(hwnd, &paint->area))
        return NULL;
    dirty = 0;
    return paint->dc;
}

static int WINAPI EndPaint(unsigned hwnd, paint_t *paint)
{
    return paint && ReleaseDC(hwnd, paint->dc);
}

static int WINAPI InvalidateRect(unsigned hwnd, void *area, int erase)
{
    (void)area; (void)erase;
    if (!GetDC(hwnd)) return 0;
    dirty = 1;
    return 1;
}

static unsigned WINAPI GetDlgItem(unsigned hwnd, unsigned id)
{
    if (GetDC(hwnd))
        for (unsigned i = 0; i < child_count; i++)
            if (children[i].id == id)
                return CHILD+i;
    return 0;
}

static int WINAPI SetWindowTextA(unsigned hwnd, const char *text)
{
    if (hwnd - CHILD >= child_count || !text)
        return 0;
    strlcpy(children[hwnd-CHILD].text, text, sizeof(children[0].text));
    dirty = 1;
    return 1;
}

static int WINAPI DestroyWindow(unsigned hwnd)
{
    if (!GetDC(hwnd)) return 0;
    int old = window;
    window = -1;
    proc(hwnd, 2, 0, 0);
    ciel_gui_close(old);
    free(canvas.items[BITMAP]);
    free(children);
    children = NULL;
    canvas = (dc_t){0};
    child_count = pressed = timer = dirty = 0;
    bar = NULL;
    return 1;
}

static unsigned WINAPI RegisterClassA(const class_t *cls)
{
    proc = cls->proc;
    return proc != NULL;
}

static int class_is(const char *name, const char *value)
{
    while (*name && tolower((unsigned char)*name) == *value) {
        name++;
        value++;
    }
    return !*name && !*value;
}

static unsigned WINAPI CreateWindowExA(unsigned ex, const char *cls, const char *title,
                                      unsigned style, int x, int y, int w, int h,
                                      unsigned parent, unsigned menu, unsigned instance, void *data)
{
    if (style & 0x40000000) {
        if (!GetDC(parent) || (uintptr_t)cls <= 65535 || child_count >= MAX_CHILDREN ||
            x < -4096 || x > 4096 || y < -4096 || y > 4096 || w < 1 || w > 4096 || h < 1 || h > 4096)
            return 0;
        int button = class_is(cls, "button");
        if (!button && !class_is(cls, "static")) return 0;
        control_t *next = realloc(children, (child_count+1)*sizeof(*children));
        if (!next) return 0;
        children = next;
        children[child_count] = (control_t){menu, x, y, w, h, button, ""};
        unsigned handle = CHILD + child_count++;
        SetWindowTextA(handle, title ? title : "");
        return handle;
    }
    if (window >= 0 || !proc)
        return 0;
    window = ciel_gui_open(title && *title ? title : "Window", w < 180 ? 320 : w, h < 120 ? 200 : h);
    if (window < 0)
        return 0;
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_CONFIRM_CLOSE, window);
    if (!resize()) {
        ciel_gui_close(window);
        window = -1;
        return 0;
    }
    canvas.background = 0xffffff;
    bar = (menu_t *)menu;
    dirty = 1;
    unsigned args[] = {(unsigned)data, instance, menu, parent, h, w, y, x, style, (unsigned)title, (unsigned)cls, ex};
    unsigned handle = window + 1;
    if (proc(handle, 1, 0, (int)args) == -1) {
        DestroyWindow(handle);
        return 0;
    }
    return handle;
}

static int WINAPI ShowWindow(unsigned hwnd, int mode)
{
    (void)mode;
    return window >= 0 && hwnd == (unsigned)window + 1;
}

static int WINAPI UpdateWindow(unsigned hwnd)
{
    if (!ShowWindow(hwnd, 1))
        return 0;
    dirty = 0;
    proc(hwnd, 15, 0, 0);
    return 1;
}

static void WINAPI PostQuitMessage(int code)
{
    quit = 1;
    status = code;
}

static int WINAPI GetMessageA(msg_t *msg, unsigned hwnd, unsigned low, unsigned high)
{
    (void)hwnd; (void)low; (void)high;
    while (!quit) {
        if (pending.id) {
            *msg = pending;
            pending.id = 0;
            return 1;
        }
        if (dirty) {
            dirty = 0;
            *msg = (msg_t){.hwnd = window + 1, .id = 15};
            return 1;
        }
        ciel_gui_event_t e;
        if (window < 0 || ciel_gui_event(window, &e) != 1)
            return -1;
        *msg = (msg_t){.hwnd = window + 1};
        if (e.type == CIEL_GUI_CLOSE || e.type == CIEL_GUI_CLOSE_REQUEST)
            msg->id = 16; /* WM_CLOSE */
        else if (e.type == CIEL_GUI_KEY) {
            msg->id = 0x100;
            msg->wparam = e.ch ? e.ch : e.code;
            if (e.ch)
                pending = (msg_t){.hwnd = window + 1, .id = 0x102, .wparam = e.ch};
        } else if (e.type == CIEL_GUI_RESIZE) {
            if (!resize()) return -1;
            msg->id = 15;
        } else if (e.type == CIEL_GUI_TIMER && timer) {
            msg->id = 0x113;
            msg->wparam = timer;
        } else if (e.type == CIEL_GUI_MOUSE) {
            msg->x = e.x; msg->y = e.y;
            msg->lparam = (unsigned)e.y << 16 | (e.x & 65535);
            unsigned down = e.code & CIEL_GUI_MOUSE_LEFT;
            msg->id = down == pressed ? 0x200 : down ? 0x201 : 0x202;
            pressed = down;
            if (msg->id == 0x202) {
                for (unsigned i = 0; i < child_count; i++) {
                    control_t *c = &children[i];
                    if (c->button && e.x >= c->x && e.x < c->x+c->w &&
                        e.y >= c->y && e.y < c->y+c->h)
                        *msg = (msg_t){window+1, 0x111, c->id, CHILD+i, 0, e.x, e.y};
                }
                if (bar && e.y >= 0 && e.y < 22 && (unsigned)e.x/96 < bar->count)
                    *msg = (msg_t){window+1, 0x111, bar->items[e.x/96].id, 0, 0, e.x, e.y};
            }
        } else
            continue;
        return 1;
    }
    *msg = (msg_t){.id = 18, .wparam = status};
    return 0;
}

static int WINAPI TranslateMessage(const msg_t *msg) { (void)msg; return 0; }
static int WINAPI DispatchMessageA(const msg_t *msg)
{
    return proc ? proc(msg->hwnd, msg->id, msg->wparam, msg->lparam) : 0;
}

static int WINAPI DefWindowProcA(unsigned hwnd, unsigned id, unsigned wp, int lp)
{
    (void)wp; (void)lp;
    if (id == 16)
        DestroyWindow(hwnd);
    if (id == 2)
        PostQuitMessage(0);
    return id == 0x81;
}

static int WINAPI SendMessageA(unsigned hwnd, unsigned id, unsigned wp, int lp)
{
    if (id == 0xf5 && hwnd - CHILD < child_count && children[hwnd-CHILD].button)
        return proc(window+1, 0x111, children[hwnd-CHILD].id, hwnd);
    return GetDC(hwnd) ? proc(hwnd, id, wp, lp) : 0;
}

static unsigned WINAPI SetTimer(unsigned hwnd, unsigned id, unsigned ms, void *fn)
{
    if (!GetDC(hwnd) || fn || !ms || ciel_gui_timer(window, ms)) return 0;
    return timer = id ? id : 1;
}
static int WINAPI KillTimer(unsigned hwnd, unsigned id)
{
    if (!GetDC(hwnd) || !timer || timer != id || ciel_gui_timer(window, 0)) return 0;
    timer = 0;
    return 1;
}

static menu_t *WINAPI CreateMenu(void) { return calloc(1, sizeof(menu_t)); }
static int WINAPI AppendMenuA(menu_t *menu, unsigned flags, unsigned id, const char *text)
{
    if (!menu || !text || menu->count == 12 || flags) return 0;
    menu->items[menu->count].id = id;
    strlcpy(menu->items[menu->count++].text, text, sizeof(menu->items[0].text));
    return 1;
}
static int WINAPI DestroyMenu(menu_t *menu)
{
    if (bar == menu) bar = NULL;
    free(menu);
    return 1;
}
static int WINAPI SetMenu(unsigned hwnd, menu_t *menu)
{
    if (!GetDC(hwnd)) return 0;
    bar = menu;
    dirty = 1;
    return 1;
}

typedef struct { const unsigned char *p; unsigned left; } reader_t;

static const unsigned char *take(reader_t *r, unsigned n)
{
    if (n > r->left) return NULL;
    const unsigned char *p = r->p;
    r->p += n;
    r->left -= n;
    return p;
}

static unsigned word(const unsigned char *p) { return p[0] | p[1] << 8; }

static int read_name(reader_t *r, char *text, unsigned capacity, unsigned *ordinal)
{
    const unsigned char *start = r->p, *p = take(r, 2);
    if (!p) return 0;
    *ordinal = 0;
    if (word(p) == 65535) {
        p = take(r, 2);
        if (!p) return 0;
        *ordinal = word(p);
        text[0] = 0;
        return 1;
    }
    while (word(p)) {
        p = take(r, 2);
        if (!p) return 0;
    }
    return to_utf8((const wide_t *)start, (r->p-start)/2, text, capacity);
}

static const wide_t *string_resource(void *module, unsigned id, unsigned *length)
{
    reader_t r = {0};
    r.p = env->resource(module, 6, (id >> 4)+1, &r.left);
    if (!r.p) return NULL;
    for (unsigned i = 0; i <= (id & 15); i++) {
        const unsigned char *n = take(&r, 2);
        if (!n) return NULL;
        *length = word(n);
        const unsigned char *s = take(&r, *length*2);
        if (!s) return NULL;
        if (i == (id & 15)) return (const wide_t *)s;
    }
    return NULL;
}

static int WINAPI LoadStringA(void *module, unsigned id, char *out, int capacity)
{
    unsigned n;
    const wide_t *s = string_resource(module, id, &n);
    if (!s || !out || capacity < 1) return 0;
    unsigned used = 0;
    for (unsigned i = 0; i < n;) {
        unsigned count = s[i] >= 0xd800 && s[i] <= 0xdbff ? 2 : 1;
        if (i+count > n || used+1 >= (unsigned)capacity) break;
        int bytes = to_utf8(s+i, count, out+used, capacity-1-used);
        if (!bytes) break;
        used += bytes;
        i += count;
    }
    out[used] = 0;
    return used;
}

static int WINAPI LoadStringW(void *module, unsigned id, wide_t *out, int capacity)
{
    unsigned n;
    const wide_t *s = string_resource(module, id, &n);
    if (!s || !out || capacity < 0) return 0;
    if (!capacity) {
        *(const wide_t **)out = s;
        return n;
    }
    if (n >= (unsigned)capacity) n = capacity-1;
    memcpy(out, s, n*2);
    out[n] = 0;
    return n;
}

static menu_t *WINAPI LoadMenuA(void *module, unsigned id)
{
    reader_t r = {0};
    r.p = env->resource(module, 4, id, &r.left);
    if (!r.p) return NULL;
    const unsigned char *header = take(&r, 4);
    if (!header || word(header) || !take(&r, word(header+2))) return NULL;
    menu_t *menu = CreateMenu();
    if (!menu) return NULL;
    for (;;) {
        unsigned ordinal;
        char text[48];
        const unsigned char *item = take(&r, 4);
        if (!item || (word(item) & ~0x80u) ||
            !read_name(&r, text, sizeof(text), &ordinal) || ordinal ||
            !AppendMenuA(menu, 0, word(item+2), text)) {
            DestroyMenu(menu);
            return NULL;
        }
        if (word(item) & 0x80) return menu;
    }
}

/* Group icon -> first classic, uncompressed 32-bit DIB. */
static object_t *WINAPI LoadIconA(void *module, unsigned id)
{
    unsigned size;
    const unsigned char *group = env->resource(module, 14, id, &size);
    if (!group || size < 20 || word(group+2) != 1 || !word(group+4)) return NULL;
    const unsigned char *dib = env->resource(module, 3, word(group+18), &size);
    if (!dib || size < 40) return NULL;
    uint32_t header[10];
    memcpy(header, dib, 40);
    unsigned w = header[1], h = header[2]/2;
    if (header[0] != 40 || header[3] != 0x200001 || header[4] ||
        !w || !h || w > 256 || h > 256 || w*h*4 > size-40)
        return NULL;
    object_t *icon = bitmap(w, h);
    if (icon)
        for (unsigned i = 0; i < h; i++)
            memcpy(icon->pixels + i*w, dib + 40 + (h-i-1)*w*4, w*4);
    return icon;
}

static int WINAPI DrawIcon(dc_t *dc, int x, int y, object_t *icon)
{
    if (!dc || !icon || x > 4096 || y > 4096) return 0;
    for (int j = 0; j < icon->height; j++)
        for (int i = 0; i < icon->width; i++) {
            unsigned color = icon->pixels[j*icon->width+i];
            if (color >> 24) fill(dc, x+i, y+j, 1, 1, color & 0xffffff);
        }
    return 1;
}
static int WINAPI DestroyIcon(object_t *icon) { free(icon); return 1; }

/* Standard DLGTEMPLATE, no DIALOGEX. A dialog owns the single top-level
 * window and dispatches its controls to the supplied dialog procedure. */
static int dialog_done, dialog_result;
static wndproc_t dialog_proc;
static int WINAPI EndDialog(unsigned hwnd, int result)
{
    if (!GetDC(hwnd) || !dialog_proc) return 0;
    dialog_done = 1;
    dialog_result = result;
    return 1;
}
static int WINAPI dialog_event(unsigned hwnd, unsigned id, unsigned wp, int lp)
{
    if (id == 1) return 0;
    if (dialog_proc(hwnd, id, wp, lp)) return 1;
    if (id == 16) EndDialog(hwnd, 2);
    if (id == 15) ReleaseDC(hwnd, GetDC(hwnd));
    if (id == 0x100 && (wp == 13 || wp == 27)) {
        unsigned cmd = wp == 13 ? 1 : 2;
        dialog_proc(hwnd, 0x111, cmd, GetDlgItem(hwnd, cmd));
    }
    return 0;
}

static int WINAPI DialogBoxParamA(void *module, unsigned id, unsigned parent, wndproc_t fn, int lp)
{
    if (window >= 0 || !fn || parent) return -1;
    reader_t r = {0};
    r.p = env->resource(module, 5, id, &r.left);
    if (!r.p) return -1;
    const unsigned char *header = take(&r, 18);
    char title[128];
    unsigned ordinal;
    if (!header || word(header+2) == 65535 || word(header+8) > MAX_CHILDREN ||
        !read_name(&r, title, sizeof(title), &ordinal) || ordinal || *title ||
        !read_name(&r, title, sizeof(title), &ordinal) || ordinal || *title ||
        !read_name(&r, title, sizeof(title), &ordinal) || ordinal)
        return -1;
    if (word(header) & 64) {
        char font[80];
        if (!take(&r, 2) || !read_name(&r, font, sizeof(font), &ordinal)) return -1;
    }
    wndproc_t saved = proc;
    proc = dialog_event;
    dialog_proc = fn;
    dialog_done = 0;
    dialog_result = -1;
    unsigned hwnd = CreateWindowExA(0, NULL, title, 0, 0, 0, word(header+14)*2+4,
                                     word(header+16)*2+24, 0, 0, (unsigned)module, NULL);
    if (!hwnd) goto done;
    for (unsigned i = 0; i < word(header+8); i++) {
        if (!take(&r, -(uintptr_t)r.p & 3)) goto done;
        const unsigned char *item = take(&r, 18);
        char cls[32], text[80];
        if (!item || !read_name(&r, cls, sizeof(cls), &ordinal)) goto done;
        if (ordinal == 128) strcpy(cls, "button");
        else if (ordinal == 130) strcpy(cls, "static");
        else if (ordinal) goto done;
        if (!read_name(&r, text, sizeof(text), &ordinal) || ordinal) goto done;
        const unsigned char *extra = take(&r, 2);
        if (!extra || word(extra) ||
            !CreateWindowExA(0, cls, text, 0x40000000, word(item+8)*2, word(item+10)*2,
                             word(item+12)*2, word(item+14)*2, hwnd, word(item+16), 0, NULL))
            goto done;
    }
    fn(hwnd, 0x110, 0, lp);
    msg_t msg;
    while (!dialog_done && GetMessageA(&msg, 0, 0, 0) > 0)
        DispatchMessageA(&msg);
done:
    if (hwnd) DestroyWindow(hwnd);
    proc = saved;
    dialog_proc = NULL;
    return dialog_result;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol)
        return NULL;
    EXPORT(MessageBoxA); EXPORT(RegisterClassA); EXPORT(CreateWindowExA);
    EXPORT(ShowWindow); EXPORT(UpdateWindow); EXPORT(GetMessageA);
    EXPORT(TranslateMessage); EXPORT(DispatchMessageA); EXPORT(DefWindowProcA);
    EXPORT(PostQuitMessage);
    EXPORT(GetDC); EXPORT(ReleaseDC); EXPORT(BeginPaint); EXPORT(EndPaint); EXPORT(GetClientRect);
    EXPORT(MessageBoxW); EXPORT(InvalidateRect); EXPORT(DestroyWindow); EXPORT(SendMessageA);
    EXPORT(GetDlgItem); EXPORT(SetWindowTextA); EXPORT(SetTimer); EXPORT(KillTimer);
    EXPORT(CreateMenu); EXPORT(AppendMenuA); EXPORT(DestroyMenu); EXPORT(SetMenu);
    EXPORT(LoadStringA); EXPORT(LoadStringW); EXPORT(LoadMenuA); EXPORT_AS("LoadMenuW", LoadMenuA);
    EXPORT(LoadIconA); EXPORT_AS("LoadIconW", LoadIconA); EXPORT(DrawIcon); EXPORT(DestroyIcon);
    EXPORT(DialogBoxParamA); EXPORT(EndDialog);
    return NULL;
}
