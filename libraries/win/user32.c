#include <ciel/api.h>
#include <stdio.h>
#include "bridge.h"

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

/* One window class and one top-level window. */
typedef int (WINAPI *wndproc_t)(unsigned, unsigned, unsigned, int);
typedef struct { unsigned style; wndproc_t proc; } class_t;
typedef struct { unsigned hwnd, id, wparam; int lparam; unsigned time; int x, y; } msg_t;
static wndproc_t proc;
static int window = -1, quit, status;

static unsigned WINAPI RegisterClassA(const class_t *cls)
{
    proc = cls->proc;
    return proc != NULL;
}

static unsigned WINAPI CreateWindowExA(unsigned ex, const char *cls, const char *title,
                                      unsigned style, int x, int y, int w, int h,
                                      unsigned parent, unsigned menu, unsigned instance, void *data)
{
    (void)ex; (void)cls; (void)style; (void)x; (void)y;
    (void)parent; (void)menu; (void)instance; (void)data;
    if (window >= 0 || !proc)
        return 0;
    window = ciel_gui_open(title && *title ? title : "Window", w < 180 ? 320 : w, h < 120 ? 200 : h);
    return window < 0 ? 0 : window + 1;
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
    proc(hwnd, 15, 0, 0); /* WM_PAINT */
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
        ciel_gui_event_t e;
        if (window < 0 || ciel_gui_event(window, &e) != 1)
            return -1;
        *msg = (msg_t){.hwnd = window + 1};
        if (e.type == CIEL_GUI_CLOSE)
            msg->id = 2; /* WM_DESTROY */
        else if (e.type == CIEL_GUI_KEY) {
            msg->id = 0x102;
            msg->wparam = e.ch;
        } else if (e.type == CIEL_GUI_RESIZE)
            msg->id = 15;
        else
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
    (void)hwnd; (void)wp; (void)lp;
    if (id == 2)
        PostQuitMessage(0);
    return 0;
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
    return NULL;
}
