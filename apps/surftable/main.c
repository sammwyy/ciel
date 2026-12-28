#include "browser.h"
#include <ciel/file_dialog.h>
#include <ciel/string.h>

enum { BACK, FORWARD, RELOAD, HOME, OPEN, TOOLS, HISTORY = 16 };
static const char *const icons[] = {"back", "forward", "refresh", "home", "folder_open"};
static const char *const hints[] = {"Back (Ctrl+Left)", "Forward (Ctrl+Right)", "Reload (F5)",
                                    "Start page", "Open a file (Ctrl+O)"};
static ciel_widget_view_t ui;
static ciel_file_portal_t picker;
static ciel_input_edit_t edit;
static page_t *page;
static char address[URL_SIZE];
static struct { char url[URL_SIZE]; int scroll; } history[HISTORY];
static int current = -1, entries, scroll, hot = -1;
static bool editing, dragging;
static const char *focus, *hover, *error;
static bool loading;

static int tools(void)
{
    return ui.width >= 310 ? TOOLS : ui.width >= 200 ? 2 : 0;
}

static ciel_box_t field(void)
{
    int left = 6 + 28 * tools();
    return (ciel_box_t){left, 6, (int)ui.width - left - 55, 26};
}

static int visible(void)
{
    return ui.height > BAR + STATUS ? (int)ui.height - BAR - STATUS : 1;
}

static ciel_scrollbar_t scrollbar(void)
{
    return (ciel_scrollbar_t){(int)ui.width - TRACK, BAR, TRACK, visible(), scroll,
                              visible(), page ? page->height : 0};
}

static void move(int y)
{
    int max = page ? page->height - visible() : 0;
    scroll = y <= 0 || max <= 0 ? 0 : y > max ? max : y;
    hover = NULL;
    ui.dirty = true;
}

static void layout(ciel_widget_view_t *view, void *context)
{
    (void)context;
    int width = (int)view->width - TRACK;
    if (page && page->width != width) {
        focus = hover = NULL;
        page_layout(page, width);
    }
    move(scroll);
}

static void reset_address(void)
{
    if (current >= 0)
        strcpy(address, history[current].url);
    edit = (ciel_input_edit_t){0};
    editing = false;
}

/* History retains URLs and scroll offsets, never entire previous documents. */
static void navigate(const char *url, int target, bool reload)
{
    char path[URL_SIZE], fragment[URL_SIZE];
    if (ciel_strlcpy(path, url, sizeof(path)) >= sizeof(path))
        return;
    char *hash = strchr(path, '#');
    strcpy(fragment, hash ? hash : "");
    if (hash)
        *hash = 0;
    if (*path == '/')
        path[strcspn(path, "?")] = 0;
    if (current >= 0)
        history[current].scroll = scroll;
    error = focus = hover = NULL;
    hot = -1;
    editing = false;
    ui.dirty = true;
    if (reload || !page || strcmp(path, page->source.url)) {
        loading = true;
        ciel_widget_flush(&ui);
        page_t *next = page_open(path, &error);
        loading = false;
        ui.dirty = true;
        if (!next) {
            if (current >= 0)
                reset_address();
            return;
        }
        page_close(page);
        page = next;
        page_layout(page, (int)ui.width - TRACK);
    }
    if (target < 0) {
        if (current == HISTORY - 1) {
            memmove(history, history + 1, (HISTORY - 1) * sizeof(*history));
            current--;
        }
        current++;
        entries = current + 1;
        history[current].scroll = 0;
        for (unsigned i = 0; *fragment && i < page->targets; i++)
            if (!strcmp(page->anchors[i].id, fragment + 1))
                history[current].scroll = page->anchors[i].y;
    } else
        current = target;
    strcpy(history[current].url, page->source.url);
    if (strlen(page->source.url) + strlen(fragment) < URL_SIZE)
        strcat(history[current].url, fragment);
    reset_address();
    move(history[current].scroll);
}

static void visit(const char *base, const char *ref)
{
    char url[URL_SIZE];
    if (resolve(base, ref, url)) {
        if (!base)
            strcpy(address, url);
        navigate(url, -1, false);
    } else {
        error = "Invalid or unsupported address";
        ui.dirty_footer = STATUS;
    }
}

static void action(int tool)
{
    if (tool == BACK && current > 0)
        navigate(history[current - 1].url, current - 1, false);
    else if (tool == FORWARD && current + 1 < entries)
        navigate(history[current + 1].url, current + 1, false);
    else if (tool == RELOAD && current >= 0)
        navigate(history[current].url, current, true);
    else if (tool == HOME)
        visit(NULL, "about:home");
    else if (tool == OPEN) {
        const char *path = page && *page->source.url == '/' ? page->source.url : NULL;
        if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, path, CIEL_PATH_DOCUMENTS, "html,htm"))
            error = "Cannot open Files";
        ui.dirty_footer = STATUS;
    }
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    int w = v->width, h = v->height;
    const ciel_gui_theme_t *t = c->theme;
    if (page)
        page_draw(page, c, scroll, focus);
    else {
        ciel_canvas_fill(c, 0, 0, w, h, t->surface);
        if (!loading && error) {
            ciel_canvas_text(c, 20, BAR + 24, w - 48, "Could not open this page", t->danger);
            ciel_canvas_text(c, 20, BAR + 54, w - 48, error, t->foreground);
            ciel_canvas_text(c, 20, BAR + 92, w - 48, "Ctrl+L to edit the address", t->muted);
        }
    }
    ciel_canvas_scrollbar(c, scrollbar());
    if (c->ty < BAR) {
        ciel_canvas_gradient(c, 0, 0, w, BAR, t->panel_light, t->panel);
        ciel_canvas_fill(c, 0, BAR - 1, w, 1, t->border);
        for (int i = 0; i < tools(); i++) {
            int x = 6 + i * 28;
            if (i == hot)
                ciel_canvas_button(c, x, 6, 26, 26, NULL, false);
            ciel_canvas_icon(c, icons[i], x + 5, 11, 16);
        }
        if (field().width > 16)
            ciel_canvas_input(c, field(), address, &edit, editing);
        ciel_canvas_button(c, w - 49, 6, 43, 26, "Go", false);
    }
    if (c->ty + c->height > h - STATUS) {
        ciel_canvas_fill(c, 0, h - STATUS, w, STATUS, t->panel);
        ciel_canvas_fill(c, 0, h - STATUS, w, 1, t->border);
        const char *label = loading ? "Loading..." : hot >= 0 ? hints[hot] : hover ? hover :
            error ? error : focus ? focus : !page ? "" : page->limited ? "Page truncated: layout limit" :
            page->partial ? "Some styles could not be loaded" : *page->title ? page->title : "Done";
        ciel_canvas_text(c, 8, h - 20, w - 24, label, label == error ? t->danger : t->foreground);
    }
}

static const char *link_at(int x, int y)
{
    if (!page || y < BAR || y >= BAR + visible() || x >= page->width)
        return NULL;
    y += scroll - BAR;
    for (unsigned i = 0; i < page->count; i++) {
        box_t *b = &page->boxes[i];
        if (!b->link || x < b->x || y < b->y || y >= b->y + b->h)
            continue;
        int end = b->x + b->w;
        if (i + 1 < page->count && b[1].link == b->link && b[1].y == b->y)
            end = b[1].x;
        if (x < end)
            return b->link;
    }
    return NULL;
}

static void select_link(bool reverse)
{
    if (!page || !page->count)
        return;
    int n = page->count, step = reverse ? -1 : 1;
    int i = reverse ? n - 1 : 0;
    if (focus) {
        while (i >= 0 && i < n && page->boxes[i].link != focus)
            i += step;
        i = (i + step + n) % n;
    }
    for (int j = 0; j < n; j++, i = (i + step + n) % n) {
        box_t *b = &page->boxes[i];
        if (!b->link || b->link == focus)
            continue;
        focus = b->link;
        hover = error = NULL;
        if (b->y < scroll || b->y + b->h > scroll + visible())
            move(b->y - 8);
        ui.dirty = true;
        return;
    }
}

static void key(const ciel_gui_event_t *e)
{
    bool ctrl = e->mods & CIEL_MOD_CTRL;
    unsigned ch = e->ch | 32;
    if (ctrl && ch == 'l') {
        editing = true;
        ciel_input_begin(&edit, address, true);
        focus = hover = error = NULL;
        ui.dirty = true;
    } else if (ctrl && ch == 'o')
        action(OPEN);
    else if (e->code == CIEL_KEY_F5 || (ctrl && ch == 'r'))
        action(RELOAD);
    else if (ctrl && (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT))
        action(e->code == CIEL_KEY_LEFT ? BACK : FORWARD);
    else if (e->code == CIEL_KEY_ESCAPE) {
        reset_address();
        focus = hover = error = NULL;
        ui.dirty = true;
    } else if (e->code == CIEL_KEY_TAB) {
        if (editing)
            reset_address();
        select_link(e->mods & CIEL_MOD_SHIFT);
        ui.dirty_header = BAR;
    } else if (editing) {
        if (e->code == CIEL_KEY_ENTER)
            visit(NULL, address);
        else if (ciel_input_event(&edit, field(), address, sizeof(address), e))
            ui.dirty_header = BAR;
    } else if (e->code == CIEL_KEY_ENTER && focus && page)
        visit(page->source.url, focus);
    else if (e->code == CIEL_KEY_BACKSPACE)
        action(BACK);
    else if (e->code == CIEL_KEY_UP || e->code == CIEL_KEY_DOWN)
        move(scroll + (e->code == CIEL_KEY_UP ? -24 : 24));
    else if (e->code == CIEL_KEY_PAGEUP || e->code == CIEL_KEY_PAGEDOWN || e->ch == ' ')
        move(scroll + (e->code == CIEL_KEY_PAGEUP ? -1 : 1) * (visible() - 16));
    else if (e->code == CIEL_KEY_HOME || e->code == CIEL_KEY_END)
        move(page && e->code == CIEL_KEY_END ? page->height : 0);
}

static void mouse(const ciel_gui_event_t *e)
{
    int x = e->x, y = e->y;
    int tool = x >= 6 && x < field().x && y >= 6 && y < 32 ? (x - 6) / 28 : -1;
    if (e->type == CIEL_GUI_HOVER) {
        const char *link = link_at(x, y);
        if (hot != tool)
            ui.dirty_header = BAR;
        if (hover != link || hot != tool)
            ui.dirty_footer = STATUS;
        hot = tool;
        hover = link;
        return;
    }
    if (e->ch) {
        move(scroll - (int)e->ch * 48);
        return;
    }
    if (dragging) {
        dragging = e->mods & CIEL_GUI_MOUSE_LEFT;
        if (dragging)
            move(ciel_scrollbar_position(scrollbar(), y));
        return;
    }
    if (ciel_input_event(&edit, field(), address, sizeof(address), e)) {
        editing = true;
        ui.dirty_header = BAR;
        return;
    }
    if (!(e->code & CIEL_GUI_MOUSE_LEFT))
        return;
    if (tool >= 0)
        action(tool);
    else if (y >= 6 && y < 32 && x >= (int)ui.width - 49)
        visit(NULL, address);
    else if (y >= BAR && y < BAR + visible()) {
        if (editing)
            reset_address();
        focus = NULL;
        ui.dirty = true;
        const char *link = link_at(x, y);
        if (x >= (int)ui.width - TRACK) {
            dragging = true;
            move(ciel_scrollbar_position(scrollbar(), y));
        } else if (link)
            visit(page->source.url, link);
    }
}

int main(int argc, char **argv)
{
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Surftable", roomy ? 720 : 556, roomy ? 470 : 350) < 0)
        return 1;
    ui.on_layout = layout;
    ui.on_paint = paint;
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    visit(NULL, argc > 1 ? argv[1] : "about:home");
    ciel_gui_event_t e;
    while (ciel_widget_pump(&ui, &e) == 1 && e.type != CIEL_GUI_CLOSE) {
        if (picker.pid) {
            int choice = ciel_portal_poll(&picker);
            char path[CIEL_PATH_MAX];
            if (choice == CIEL_DIALOG_ACCEPT && !ciel_portal_result(&picker, 0, path, sizeof(path)))
                visit(NULL, path);
            else if (choice < 0) {
                error = "Could not open the selected file";
                ui.dirty_footer = STATUS;
            }
            continue;
        }
        if (ciel_input_popup(&ui, &e, field(), &edit, address, sizeof(address)))
            continue;
        if (e.type == CIEL_GUI_KEY)
            key(&e);
        else if (e.type == CIEL_GUI_MOUSE || e.type == CIEL_GUI_HOVER)
            mouse(&e);
        else if (e.type == CIEL_GUI_BLUR)
            dragging = edit.dragging = false;
        else
            ciel_widget_event(&ui, &e);
    }
    if (picker.pid)
        ciel_portal_cancel(&picker);
    page_close(page);
    ciel_widget_close(&ui);
    return 0;
}
