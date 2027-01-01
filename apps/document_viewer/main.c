#include "document.h"
#include <ciel/file_dialog.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

enum { OPEN = 1, RELOAD, FIND, COPY, FIT, ACTUAL, IN, OUT, BACK, FORWARD, FIRST, LAST, CLOSE };
enum { BAR = CIEL_MENU_HEIGHT, TOP = BAR + 32, FOOT = 24, TRACK = 16, PAD = 12 };
#define COUNT(a) (sizeof(a) / sizeof(*(a)))
#define ITEM(label, id) {label, id, false, false}
static ciel_menu_item_t files[] = {
    ITEM("Open...       Ctrl+O", OPEN), ITEM("Reload            F5", RELOAD),
    ITEM("Close            Esc", CLOSE)
};
static ciel_menu_item_t edit[] = {
    ITEM("Find on page    Ctrl+F", FIND), ITEM("Copy page text  Ctrl+C", COPY)
};
static ciel_menu_item_t views[] = {
    ITEM("Fit width         0", FIT), ITEM("Actual size       1", ACTUAL),
    ITEM("Zoom in           +", IN), ITEM("Zoom out          -", OUT)
};
static ciel_menu_item_t go[] = {
    ITEM("Previous page   PgUp", BACK), ITEM("Next page       PgDn", FORWARD),
    ITEM("First page      Home", FIRST), ITEM("Last page        End", LAST)
};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", files), CIEL_MENU("Edit", edit), CIEL_MENU("View", views), CIEL_MENU("Go", go)
};
static const ciel_tool_t tools[] = {
    {"Open", "folder_open"}, {NULL, "refresh"}, {NULL, "search"}
};
static ciel_draw_command_t commands[COUNT(tools)];
static ciel_display_list_t toolbar = {commands, 0, COUNT(tools)};
static ciel_widget_view_t ui;
static ciel_file_portal_t picker;
static document_t doc;
static char path[CIEL_PATH_MAX], query[80], counter[32], percent[12], status[96];
static ciel_input_edit_t search;
static bool closing, fit = true, finding;
static int scroll, pan, zoom = 100, drag, dx, dy, match = -1;
static unsigned match_offset;
static const char *notice;
static ciel_scrollbar_t bar;
static ciel_box_t paper;
static int min(int a, int b) { return a < b ? a : b; }
static int max(int a, int b) { return a > b ? a : b; }
static int scaled(int v) { return v * zoom / 100; }
static int top(void) { return TOP + (finding ? 32 : 0); }
static ciel_box_t field(void) { return (ciel_box_t){56, TOP + 4, max(32, (int)ui.width - 158), 24}; }

static void load(const char *name)
{
    reader_open();
    notice = document_open(&doc, name);
    if (!notice) {
        if (name != path)
            strlcpy(path, name, sizeof(path));
        fit = true;
        scroll = pan = 0;
        match = -1;
    }
    ui.dirty = true;
}

static void turn(int index)
{
    if (!doc.pages || index < 0 || (unsigned)index >= doc.pages)
        return;
    notice = document_page(&doc, index);
    if (!notice) {
        scroll = pan = 0;
        match = -1;
    }
    ui.dirty = true;
}

static void copy(void)
{
    char text[CIEL_CLIPBOARD_MAX];
    layout_t *l = &doc.layout;
    unsigned n = 0;
    int bottom = 0, right = 0;
    for (unsigned i = 0; i < l->count; i++) {
        run_t *r = l->runs + i;
        if (!r->size || r->page != l->page) continue;
        if (n + r->size + 2 > sizeof(text)) {
            notice = "Page text exceeds the clipboard limit";
            return;
        }
        if (n && r->y >= bottom - 2) text[n++] = '\n';
        else if (n && r->x > right + 3) text[n++] = ' ';
        memcpy(text + n, l->text + r->offset, r->size);
        n += r->size;
        bottom = r->y + r->h;
        right = r->x + r->w;
    }
    notice = !n ? "No text on this page" :
             ciel_clipboard_set(text, n, CIEL_CLIPBOARD_TEXT) ? "Cannot copy text" : "Page text copied";
}

static void find(void)
{
    layout_t *l = &doc.layout;
    unsigned n = strlen(query);
    if (!n) return;
    for (unsigned i = 0; i < l->count + (match >= 0); i++) {
        unsigned id = ((match < 0 ? 0 : match) + i) % l->count;
        run_t *r = l->runs + id;
        if (r->page != l->page || r->size < n) continue;
        unsigned from = !i && match >= 0 ? match_offset + n : 0;
        for (unsigned j = from; j <= r->size - n; j++) {
            unsigned k = 0;
            while (k < n && tolower((unsigned char)query[k]) ==
                            tolower((unsigned char)l->text[r->offset + j + k])) k++;
            if (k == n) {
                match = id;
                match_offset = j;
                scroll = scaled(r->y) - bar.visible / 3;
                pan = scaled(r->x) + (int)((int64_t)scaled(r->w) * j / r->size) - bar.x / 3;
                notice = NULL;
                return;
            }
        }
    }
    match = -1;
    notice = "No match on this page";
}

static void action(ciel_widget_view_t *v, unsigned id, void *ctx)
{
    (void)ctx;
    if (!doc.pages && id != OPEN && id != CLOSE && !(id == RELOAD && *path))
        return;
    notice = NULL;
    v->dirty = true;
    drag = 0;
    switch (id) {
    case OPEN:
        if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, path,
                               CIEL_PATH_DOCUMENTS, "pdf,docx,odt"))
            notice = "Cannot open file dialog";
        break;
    case RELOAD: load(path); break;
    case COPY: copy(); break;
    case FIND:
        finding = true;
        ciel_input_begin(&search, query, true);
        break;
    case BACK: turn((int)doc.layout.page - 1); break;
    case FORWARD: turn(doc.layout.page + 1); break;
    case FIRST: turn(0); break;
    case LAST: turn((int)doc.pages - 1); break;
    case FIT: fit = true; break;
    case IN:
    case OUT:
    case ACTUAL: {
        int old = zoom;
        fit = false;
        zoom = id == ACTUAL ? 100 : min(300, max(25, zoom + (id == IN ? 25 : -25)));
        scroll = scroll * zoom / old;
        pan = (pan + bar.x / 2) * zoom / old - bar.x / 2;
        break;
    }
    case CLOSE: closing = true; break;
    }
}

static void prepare(ciel_widget_view_t *v, void *ctx)
{
    (void)ctx;
    layout_t *l = &doc.layout;
    int w = v->width, area = w - TRACK, visible = max(1, (int)v->height - top() - FOOT);
    if (fit && l->width)
        zoom = max(1, min(300, (area - 2 * PAD) * 100 / (int)l->width));
    int pw = scaled(l->width), ph = scaled(l->height);
    pan = min(max(pan, 0), max(0, pw + 2 * PAD - area));
    scroll = min(max(scroll, 0), max(0, ph + 2 * PAD - visible));
    paper = (ciel_box_t){max(PAD, (area - pw) / 2) - pan,
                         top() + max(PAD, (visible - ph) / 2) - scroll, pw, ph};
    bar = (ciel_scrollbar_t){area, top(), TRACK, visible, scroll, visible, ph + 2 * PAD};
    unsigned count = doc.pages ? COUNT(tools) : *path ? 2 : 1;
    ciel_toolbar_layout(&toolbar, tools, count, 132, doc.pages && w < 480);
    for (unsigned i = 0; i < toolbar.count; i++)
        commands[i].y += BAR + 2;
    snprintf(counter, sizeof(counter), "%u / %u", doc.pages ? l->page + 1 : 0, doc.pages);
    snprintf(percent, sizeof(percent), "%d%%", zoom);
    snprintf(status, sizeof(status), "%s%s", doc.pdf ? "PDF" : doc.format == OFFICE_DOCX ? "DOCX" : "ODT",
             l->partial ? " - simplified" : doc.pdf ? "" : " - reading view");
    files[1].disabled = !*path;
    edit[0].disabled = edit[1].disabled = !doc.pages;
    views[0].disabled = views[1].disabled = !doc.pages;
    views[0].checked = fit;
    views[1].checked = !fit && zoom == 100;
    views[2].disabled = !doc.pages || zoom >= 300;
    views[3].disabled = !doc.pages || zoom <= 25;
    go[0].disabled = go[2].disabled = !l->page;
    go[1].disabled = go[3].disabled = l->page + 1 >= doc.pages;
}

static void paint_page(ciel_canvas_t *c)
{
    layout_t *l = &doc.layout;
    int x = paper.x, y = paper.y;
    ciel_canvas_fill(c, x + 3, y + 3, paper.width, paper.height, 0x304057);
    ciel_canvas_frame(c, x - 1, y - 1, paper.width + 2, paper.height + 2, 0x425369);
    ciel_canvas_fill(c, x, y, paper.width, paper.height, 0xffffff);
    for (unsigned i = 0; i < l->count; i++) {
        run_t *r = l->runs + i;
        if (r->page != l->page) continue;
        int left = x + scaled(r->x), py = y + scaled(r->y);
        int w = max(1, scaled(r->w)), h = max(1, scaled(r->h));
        if (py > c->ty + c->height || py + h + 2 < c->ty ||
            left > c->tx + c->width || left + w + 4 < c->tx) continue;
        if (r->pixels)
            ciel_canvas_image(c, left, py, w, h, r->pixels, r->iw, r->ih);
        else if (!r->size)
            ciel_canvas_fill(c, left, py, w, h, r->color);
        else {
            reader_run_t run = {.text = l->text + r->offset, .bytes = r->size, .x = left,
                .w = w + 2, .size = min(h >= 8 && h < 11 ? 11 : h, 192), .bold = r->flags & OFFICE_BOLD,
                .italic = r->flags & OFFICE_ITALIC};
            unsigned used;
            int natural = reader_fit(run.text, run.bytes, run.size, run.bold, false, 32767, &used);
            if (natural)
                run.scale = max(20, min(160, (w * 4096 + natural / 2) / natural));
            if ((int)i == match) {
                int prefix = reader_fit(run.text, match_offset, run.size, run.bold, false, 32767, &used);
                int length = reader_fit(query, strlen(query), run.size, run.bold, false, 32767, &used);
                ciel_canvas_fill(c, left + prefix * run.scale / 4096, py,
                                 length * run.scale / 4096 + 1, run.size + 1, 0xffe482);
            }
            reader_paint(c, &run, py, r->color);
            if (r->flags & OFFICE_UNDERLINE)
                ciel_canvas_fill(c, left, py + h, w, 1, r->color);
        }
    }
}

static int nav_x(void) { return ((int)ui.width - (ui.width >= 480 ? 200 : 144)) / 2; }

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *ctx)
{
    (void)ctx;
    const ciel_gui_theme_t *t = c->theme;
    int w = v->width, bottom = (int)v->height - FOOT;
    ciel_canvas_fill(c, 0, top(), w, bar.height, ciel_color_midpoint(t->terminal_bg, t->muted));
    if (doc.pages) {
        paint_page(c);
        ciel_canvas_scrollbar(c, bar);
    } else {
        ciel_canvas_icon(c, "text", w / 2 - 16, (TOP + bottom) / 2 - 36, 32);
        ciel_canvas_text(c, w / 2 - 92, (TOP + bottom) / 2 + 8, w, "Open or drop a document", 0xffffff);
    }
    if (c->ty < top()) {
        ciel_canvas_gradient(c, 0, BAR, w, top() - BAR, t->panel_light, t->panel);
        ciel_canvas_replay(c, &toolbar);
        int a = nav_x();
        if (doc.pages && w >= 360) {
            ciel_canvas_button(c, a, BAR + 4, 26, 24, NULL, false);
            ciel_canvas_icon(c, "back", a + 5, BAR + 8, 16);
            ciel_canvas_button(c, a + 130, BAR + 4, 26, 24, NULL, false);
            ciel_canvas_icon(c, "forward", a + 135, BAR + 8, 16);
            ciel_canvas_text(c, a + 78 - (int)strlen(counter) * 4, BAR + 8, 100, counter, t->foreground);
        }
        if (doc.pages && w >= 480) {
            ciel_canvas_button(c, w - 193, BAR + 4, 26, 24, "-", false);
            ciel_canvas_button(c, w - 167, BAR + 4, 56, 24, percent, !fit && zoom == 100);
            ciel_canvas_button(c, w - 111, BAR + 4, 26, 24, "+", false);
            ciel_canvas_button(c, w - 79, BAR + 4, 74, 24, "Fit", fit);
        }
        if (finding) {
            ciel_canvas_text(c, 10, TOP + 8, 42, "Find", t->foreground);
            ciel_canvas_input(c, field(), query, &search, true);
            ciel_canvas_button(c, w - 96, TOP + 4, 58, 24, "Next", false);
            ciel_canvas_button(c, w - 32, TOP + 4, 26, 24, "x", false);
        }
        ciel_canvas_fill(c, 0, top() - 1, w, 1, t->border);
    }
    if (c->ty + c->height > bottom) {
        ciel_canvas_gradient(c, 0, bottom, w, FOOT, t->background, t->panel);
        ciel_canvas_fill(c, 0, bottom, w, 1, t->border);
        int split = w;
        if (!notice && doc.pages) {
            split -= 26 + (int)font_measure(c->font, status, 64);
            ciel_canvas_fill(c, split, bottom + 4, 1, 16, t->border);
            ciel_canvas_text(c, split + 8, bottom + 5, w - split - 8, status, t->foreground);
        }
        const char *base = strrchr(path, '/');
        ciel_canvas_text(c, 9, bottom + 5, split - 16, notice ? notice : base ? base + 1 : path,
                         t->foreground);
    }
}

static void key(const ciel_gui_event_t *e)
{
    unsigned k = tolower(e->ch);
    if (e->code == CIEL_KEY_ESCAPE)
        closing = true;
    else if (e->code == CIEL_KEY_F5)
        action(&ui, RELOAD, NULL);
    else if ((e->mods & CIEL_MOD_CTRL) && (k == 'o' || k == 'c' || k == 'f'))
        action(&ui, k == 'o' ? OPEN : k == 'c' ? COPY : FIND, NULL);
    else if (e->code == CIEL_KEY_PAGEUP || e->code == CIEL_KEY_PAGEDOWN)
        action(&ui, e->code == CIEL_KEY_PAGEUP ? BACK : FORWARD, NULL);
    else if (e->code == CIEL_KEY_HOME || e->code == CIEL_KEY_END)
        action(&ui, e->code == CIEL_KEY_HOME ? FIRST : LAST, NULL);
    else if (e->code == CIEL_KEY_UP || e->code == CIEL_KEY_DOWN)
        scroll += e->code == CIEL_KEY_UP ? -36 : 36;
    else if (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT)
        pan += e->code == CIEL_KEY_LEFT ? -48 : 48;
    else if (k == '0' || k == '1' || k == '+' || k == '=' || k == '-')
        action(&ui, k == '0' ? FIT : k == '1' ? ACTUAL : k == '-' ? OUT : IN, NULL);
    else return;
    ui.dirty = true;
}

static void mouse(const ciel_gui_event_t *e)
{
    int x = e->x, y = e->y, w = ui.width;
    if (drag) {
        if (drag == 1) scroll = ciel_scrollbar_position(bar, y);
        else {
            scroll = dy - y;
            pan = dx - x;
        }
        if (!(e->mods & CIEL_GUI_MOUSE_LEFT)) drag = 0;
    } else if (e->ch) {
        int old = scroll, bottom = max(0, bar.count - bar.visible);
        scroll -= (int)e->ch * 56;
        if (old == bottom && scroll > bottom && doc.layout.page + 1 < doc.pages)
            action(&ui, FORWARD, NULL);
        if (!old && scroll < 0 && doc.layout.page) {
            action(&ui, BACK, NULL);
            if (!notice) scroll = 100000;
        }
    } else if (e->code & CIEL_GUI_MOUSE_LEFT) {
        if (doc.pages && y >= top() && y < (int)ui.height - FOOT) {
            drag = x >= bar.x ? 1 : 2;
            if (drag == 1) scroll = ciel_scrollbar_position(bar, y);
            dx = x + pan;
            dy = y + scroll;
        } else if (y >= BAR && y < TOP) {
            int tool = ciel_toolbar_at(&toolbar, x, y);
            int a = nav_x();
            if (tool >= 0) action(&ui, OPEN + tool, NULL);
            else if (w >= 360 && x >= a && x < a + 26) action(&ui, BACK, NULL);
            else if (w >= 360 && x >= a + 130 && x < a + 156) action(&ui, FORWARD, NULL);
            else if (w >= 480 && x >= w - 193 && x < w - 5)
                action(&ui, x < w - 167 ? OUT : x < w - 111 ? ACTUAL : x < w - 85 ? IN : FIT, NULL);
        }
    } else return;
    ui.dirty = true;
}

static void event(const ciel_gui_event_t *e)
{
    if (e->type == CIEL_GUI_BLUR || e->type == CIEL_GUI_RESIZE)
        drag = 0;
    if (picker.pid) {
        int choice = ciel_portal_poll(&picker);
        if (choice == CIEL_DIALOG_ACCEPT) {
            char name[CIEL_PATH_MAX];
            if (!ciel_portal_result(&picker, 0, name, sizeof(name)))
                load(name);
        } else if (choice < 0)
            notice = "File dialog failed";
        if (choice != CIEL_DIALOG_WAIT || e->type == CIEL_GUI_RESIZE)
            ui.dirty = true;
        return;
    }
    if (ciel_widget_event(&ui, e)) return;
    if (finding && (e->type == CIEL_GUI_KEY ||
        (e->type == CIEL_GUI_MOUSE && e->y >= TOP && e->y < top()))) {
        bool click = e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT);
        if ((e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_ESCAPE) ||
            (click && e->x >= (int)ui.width - 32)) {
            finding = false;
            match = -1;
            notice = NULL;
        } else if ((e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_ENTER) ||
                   (click && e->x >= (int)ui.width - 96))
            find();
        else if (ciel_input_event(&search, field(), query, sizeof(query), e)) {
            match = -1;
            notice = NULL;
        } else return;
        ui.dirty = true;
    } else if (e->type == CIEL_GUI_KEY)
        key(e);
    else if (e->type == CIEL_GUI_MOUSE && ui.menu.open < 0)
        mouse(e);
    else if (e->type == CIEL_GUI_DROP) {
        char paths[CIEL_DROP_MAX];
        if (ciel_gui_drop_read(ui.handle, e->code, paths, sizeof(paths)) > 0)
            load(paths);
    }
}

int main(int argc, char **argv)
{
    if (argc > 1 && ciel_path(CIEL_PATH_CWD, argv[1], path, sizeof(path)) < 0)
        return 1;
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Document Viewer", roomy ? 704 : 582, roomy ? 610 : 482) < 0)
        return 1;
    ui.on_prepare = prepare;
    ui.on_paint = paint;
    ui.on_action = action;
    ciel_widget_menus(&ui, menus, COUNT(menus));
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    ciel_gui_drop_target(ui.handle, CIEL_DROP_FILES);
    if (*path)
        load(path);
    ciel_gui_event_t e;
    while (!closing && ciel_widget_pump(&ui, &e) == 1 && e.type != CIEL_GUI_CLOSE)
        event(&e);
    if (picker.pid) ciel_portal_cancel(&picker);
    document_close(&doc);
    ciel_widget_close(&ui);
    return 0;
}
