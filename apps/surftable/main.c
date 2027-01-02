#include "browser.h"
#include <ciel/file_dialog.h>
#include <ciel/string.h>
#include <stdlib.h>

enum { BACK, FORWARD, RELOAD, HOME, OPEN, TOOLS, HISTORY = 16, TAB_LIMIT = 4 };
static const char *const icons[] = {"back", "forward", "refresh", "home", "folder_open"};
static const char *const hints[] = {"Back (Ctrl+Left)", "Forward (Ctrl+Right)", "Reload (F5)",
                                    "Start page", "Open a file (Ctrl+O)"};
static ciel_widget_view_t ui;
static ciel_file_portal_t picker;
typedef struct {
    page_t *page;
    transfer_t transfer;
    transfer_t file;
    resource_t *pending;
    bool direct, dl_prompted, dl_has_dest;
    char dl_dest[CIEL_PATH_MAX];
    char notice[CIEL_NAME_MAX + 24];
    struct { char *url; int scroll; } history[HISTORY];
    ciel_input_edit_t edit;
    char address[URL_SIZE], fragment[URL_SIZE], request[URL_SIZE], failure[112];
    int current, entries, scroll, destination;
    bool loading, editing, posted;
    const char *focus, *error;
} tab_t;

static tab_t *tabs[TAB_LIMIT], *tab;
static int count, selected, hot = -1;
static bool dragging, closing;
static unsigned phase;
static const char *hover;
static bool saving_page;
static tab_t *picker_tab;

static void saved(resource_t *r, const char *path)
{
    tab->error = save_resource(r, path);
    if (!tab->error) {
        strcpy(tab->notice, "Saved: ");
        const char *name = strrchr(path, '/');
        ciel_strlcpy(tab->notice + 7, name ? name + 1 : path, sizeof(tab->notice) - 7);
    }
    ui.dirty_footer = STATUS;
}

static void discard_download(tab_t *t)
{
    if (t->pending) {
        release(t->pending);
        free(t->pending);
        t->pending = NULL;
    }
    t->dl_prompted = false;
    t->dl_has_dest = false;
    t->dl_dest[0] = 0;
}

static void offer_file(resource_t *r, bool direct)
{
    char path[CIEL_PATH_MAX];
    if (tab->dl_has_dest) {
        saved(r, tab->dl_dest);
        release(r);
        tab->dl_has_dest = false;
        tab->dl_prompted = false;
        tab->dl_dest[0] = 0;
    } else if (direct && !ciel_path(CIEL_PATH_DOWNLOADS, r->name, path, sizeof(path)) &&
               ciel_file_current(path, -1) == 1) {
        saved(r, path);
        release(r);
        tab->dl_prompted = false;
    } else if (!tab->pending && (tab->pending = malloc(sizeof(*r)))) {
        *tab->pending = *r;
    } else {
        release(r);
        tab->error = "Cannot keep another download";
        tab->dl_prompted = false;
    }
    ui.dirty = true;
}

static void save_dialog(bool page)
{
    char folder[CIEL_PATH_MAX], name[CIEL_NAME_MAX];
    if (picker.pid || (page && (!tab->page || tab->loading || *tab->failure)))
        return;
    if (page)
        suggest_name(tab->page->source.url, NULL, name);
    else if (tab->pending)
        strcpy(name, tab->pending->name);
    else if (tab->file.pid > 0 && tab->file.job)
        suggest_name(tab->file.job->effective[0] ? tab->file.job->effective : tab->file.job->url,
                     tab->file.job->filename, name);
    else
        return;
    if (page && (!strchr(name, '.') || !strncmp(tab->page->source.url, "about:", 6)))
        strcpy(name, tab->page->source.plain ? "page.txt" : "page.html");
    if (ciel_path(CIEL_PATH_DOWNLOADS, NULL, folder, sizeof(folder)) ||
        ciel_portal_open(&picker, CIEL_FILE_SAVE, folder, NULL, name)) {
        tab->error = "Cannot open Save As";
        if (!page) {
            if (tab->file.pid > 0)
                load_cancel(&tab->file);
            discard_download(tab);
        }
        ui.dirty_footer = STATUS;
        return;
    }
    saving_page = page;
    picker_tab = tab;
    if (!page)
        tab->dl_prompted = true;
}

static void download(const char *url, bool direct)
{
    tab->error = hover = NULL;
    *tab->notice = 0;
    if (tab->file.pid || tab->pending)
        tab->error = "A download is already running in this tab";
    else if (!load_start(&tab->file, url, NULL, UINT32_MAX - 1, LOAD_FILE))
        tab->error = tab->file.error;
    else {
        tab->direct = direct;
        tab->dl_prompted = false;
        tab->dl_has_dest = false;
        tab->dl_dest[0] = 0;
        if (direct && tab->file.job)
            tab->file.job->dl_decision = DL_DECISION_SAVE;
    }
    ui.dirty = true;
}

static int tools(void)
{
    return ui.width >= 310 ? TOOLS : ui.width >= 200 ? 2 : 0;
}

static ciel_box_t field(void)
{
    int left = 6 + 28 * tools();
    return (ciel_box_t){left, STRIP + 6, (int)ui.width - left - 55, 26};
}

static int visible(void)
{
    return ui.height > BAR + STATUS ? (int)ui.height - BAR - STATUS : 1;
}

static ciel_scrollbar_t scrollbar(void)
{
    return (ciel_scrollbar_t){(int)ui.width - TRACK, BAR, TRACK, visible(), tab->scroll,
                              visible(), tab->page ? tab->page->height : 0};
}

static void move(int y)
{
    page_t *p = tab->page;
    int max = p ? p->height - visible() : 0;
    tab->scroll = y <= 0 || max <= 0 ? 0 : y > max ? max : y;
    if (p && (tab->scroll < p->first_y || tab->scroll + visible() > p->last_y)) {
        tab->focus = NULL;
        page_layout(p, (int)ui.width - TRACK, tab->scroll, visible());
    }
    hover = NULL;
    ui.dirty = true;
}

static void layout(ciel_widget_view_t *view, void *context)
{
    (void)context;
    int width = (int)view->width - TRACK;
    page_t *page = tab->page;
    if (page && (page->width != width || page->viewport != visible())) {
        tab->focus = hover = NULL;
        page_layout(page, width, tab->scroll, visible());
    }
    move(tab->scroll);
}

static void reset_address(void)
{
    if (*tab->failure)
        strcpy(tab->address, tab->request);
    else if (tab->current >= 0)
        strcpy(tab->address, tab->history[tab->current].url);
    tab->edit = (ciel_input_edit_t){0};
    tab->editing = false;
}

static void failure(const char *reason)
{
    ciel_strlcpy(tab->failure, reason, sizeof(tab->failure));
    tab->loading = false;
    tab->error = NULL;
    reset_address();
    ui.dirty = true;
}

/* History retains URLs and scroll offsets, never entire previous documents. */
static void remember(int target)
{
    page_t *page = tab->page;
    strcpy(tab->address, page->source.url);
    if (strlen(tab->address) + strlen(tab->fragment) < URL_SIZE)
        strcat(tab->address, tab->fragment);
    char *entry = strdup(tab->address);
    if (!entry) {
        tab->error = "Cannot save history";
        return;
    }
    int current = tab->current;
    if (target < 0) {
        while (tab->entries > current + 1)
            free(tab->history[--tab->entries].url);
        if (current == HISTORY - 1) {
            free(tab->history[0].url);
            memmove(tab->history, tab->history + 1, (HISTORY - 1) * sizeof(*tab->history));
            current--;
        }
        current++;
        tab->entries = current + 1;
        tab->history[current].scroll = 0;
        for (unsigned i = 0; *tab->fragment && i < page->targets; i++)
            if (!strcmp(page->anchors[i].id, tab->fragment + 1))
                tab->history[current].scroll = page->anchors[i].y;
    } else {
        current = target;
        free(tab->history[current].url);
    }
    tab->current = current;
    tab->history[current].url = entry;
    reset_address();
    move(tab->history[current].scroll);
}

static void navigate(const char *url, int target, bool reload, const char *post)
{
    char path[URL_SIZE];
    if (ciel_strlcpy(path, url, sizeof(path)) >= sizeof(path))
        return;
    char *hash = strchr(path, '#');
    strcpy(tab->fragment, hash ? hash : "");
    if (hash)
        *hash = 0;
    if (*path == '/')
        path[strcspn(path, "?")] = 0;
    if (tab->current >= 0)
        tab->history[tab->current].scroll = tab->scroll;
    tab->error = tab->focus = hover = NULL;
    *tab->failure = 0;
    hot = -1;
    tab->editing = false;
    ui.dirty = true;
    if (!post && !reload && tab->page && !strcmp(path, tab->page->source.url)) {
        if (tab->loading)
            load_cancel(&tab->transfer);
        tab->loading = false;
        remember(target);
        return;
    }
    tab->destination = target;
    tab->posted = post != NULL;
    if (url != tab->request)
        strcpy(tab->request, url);
    if (tab->page)
        reset_address();
    else
        strcpy(tab->address, tab->request);
    tab->edit = (ciel_input_edit_t){0};
    *tab->notice = 0;
    tab->loading = load_start(&tab->transfer, path, post, UINT32_MAX - 1, LOAD_PAGE);
    if (!tab->loading)
        failure(tab->transfer.error);
}

static void complete(void)
{
    resource_t result;
    int state = load_poll(&tab->transfer, &result);
    if (!state)
        return;
    ui.dirty = true;
    if (tab->loading) {
        tab->loading = false;
        if (state > 0 && !result.data) {
            reset_address();
            offer_file(&result, false);
            if (!tab->page)
                navigate("about:home", -1, false, NULL);
            return;
        }
        page_t *next = state > 0 ? page_open(&result, &tab->error) : NULL;
        if (!next) {
            if (state > 0)
                release(&result);
            failure(state > 0 ? tab->error : tab->transfer.error);
            return;
        }
        tab->focus = hover = NULL;
        page_close(tab->page);
        tab->page = next;
        page_layout(next, (int)ui.width - TRACK, 0, visible());
        remember(tab->destination);
    } else {
        page_asset(tab->page, state > 0 ? &result : NULL);
    }
    page_next_asset(tab->page, &tab->transfer);
    if (!tab->page->width)
        layout(&ui, NULL);
}

void form_submit(const char *url, const char *post, const char *problem)
{
    if (problem) {
        tab->error = problem;
        return;
    }
    navigate(url, -1, true, post);
}

static void visit(const char *base, const char *ref)
{
    char url[URL_SIZE];
    if (resolve(base, ref, url)) {
        navigate(url, -1, false, NULL);
    } else {
        tab->error = "Invalid or unsupported address";
        ui.dirty_footer = STATUS;
    }
}

static void select_tab(int index)
{
    tab = tabs[selected = index];
    hover = NULL;
    hot = -1;
    dragging = tab->edit.dragging = false;
    ui.dirty = true;
}

static bool open_tab(const char *url)
{
    tab_t *t = count < TAB_LIMIT ? calloc(1, sizeof(*t)) : NULL;
    if (!t) {
        if (tab) {
            tab->error = count == TAB_LIMIT ? "Close a tab first (Ctrl+W)" : "Not enough memory for a tab";
            ui.dirty_footer = STATUS;
        }
        return false;
    }
    t->current = -1;
    tabs[count++] = t;
    select_tab(count - 1);
    visit(NULL, url);
    return true;
}

static void close_tab(int index)
{
    tab_t *t = tabs[index];
    if (picker.pid && picker_tab == t) {
        ciel_portal_cancel(&picker);
        picker_tab = NULL;
    }
    load_cancel(&t->transfer);
    load_cancel(&t->file);
    discard_download(t);
    page_close(t->page);
    for (int i = 0; i < t->entries; i++)
        free(t->history[i].url);
    free(t);
    count--;
    memmove(tabs + index, tabs + index + 1, (count - index) * sizeof(*tabs));
    if (count)
        select_tab(selected - (index < selected || selected == count));
    else
        closing = true;
}

static void stop(void)
{
    media_t *m = tab->page ? tab->page->media : NULL;
    while (m && !player_loading(m)) m = m->next;
    if (!tab->loading && m)
        player_close(m);
    else if (!tab->loading && tab->file.pid) {
        if (picker.pid && picker_tab == tab && !saving_page) {
            ciel_portal_cancel(&picker);
            picker_tab = NULL;
        }
        load_cancel(&tab->file);
        discard_download(tab);
    } else
        load_cancel(&tab->transfer);
    tab->loading = false;
    reset_address();
    ui.dirty = true;
}

static void edit_address(void)
{
    if (tab->loading)
        stop();
    tab->editing = true;
    if (tab->page)
        tab->page->active = NULL;
    ciel_input_begin(&tab->edit, tab->address, true);
    tab->focus = hover = tab->error = NULL;
    ui.dirty = true;
}

static void action(int tool)
{
    int current = tab->current;
    if (tool == BACK && (tab->loading || *tab->failure)) {
        *tab->failure = 0;
        stop();
        if (!tab->page)
            visit(NULL, "about:home");
    } else if (tool == RELOAD && *tab->failure) {
        if (tab->posted)
            action(BACK);
        else
            navigate(tab->request, tab->destination, true, NULL);
    } else if (tool == BACK && current > 0)
        navigate(tab->history[current - 1].url, current - 1, false, NULL);
    else if (tool == FORWARD && current + 1 < tab->entries)
        navigate(tab->history[current + 1].url, current + 1, false, NULL);
    else if (tool == RELOAD && current >= 0)
        navigate(tab->history[current].url, current, true, NULL);
    else if (tool == HOME)
        visit(NULL, "about:home");
    else if (tool == OPEN) {
        const char *path = tab->page && *tab->page->source.url == '/' ? tab->page->source.url : NULL;
        if (ciel_portal_beside(&picker, CIEL_FILE_OPEN, path, CIEL_PATH_DOCUMENTS, "html,htm"))
            tab->error = "Cannot open Files";
        ui.dirty_footer = STATUS;
    }
}

static void label(ciel_canvas_t *c, int x, int y, int w, int size, const char *text,
                  bool bold, uint32_t color)
{
    box_t b = {.x = x, .w = w, .text = text, .size = size, .bold = bold};
    reader_draw(c, &b, y, color);
}

static int tab_width(void)
{
    int w = ((int)ui.width - 38) / count;
    return w > 180 ? 180 : w < 12 ? 12 : w;
}

static bool busy(const tab_t *t)
{
    for (media_t *m = t->page ? t->page->media : NULL; m; m = m->next)
        if (player_loading(m)) return true;
    return t->transfer.pid > 0 || t->file.pid > 0;
}

static void spinner(ciel_canvas_t *c, int x)
{
    static const int8_t offset[] = {0, 4, 5, 4, 0, -4, -5, -4};
    for (unsigned i = 0; i < 8; i++) {
        unsigned age = (phase - i) & 7;
        if (age < 6)
            ciel_canvas_fill(c, x + offset[i], 15 - offset[(i + 2) & 7], 3, 3,
                             age <= 2 ? c->theme->accent : c->theme->border);
    }
}

static void strip(ciel_canvas_t *c)
{
    int w = tab_width(), edges[TAB_LIMIT + 1];
    const char *empty[TAB_LIMIT] = {"", "", "", ""};
    for (int i = 0; i <= count; i++)
        edges[i] = 4 + i * w;
    ciel_canvas_fill(c, 0, 0, ui.width, STRIP, c->theme->background);
    ciel_canvas_tabs(c, edges, 3, STRIP - 3, empty, count, selected);
    for (int i = 0; i < count; i++) {
        tab_t *t = tabs[i];
        const char *title = *t->failure ? "Page unavailable" :
            !t->page || !strcmp(t->page->source.url, "about:home") ? "New tab" :
            *t->page->title ? t->page->title : t->page->source.url;
        int pad = busy(t) && w >= 42 ? 18 : 0;
        if (pad)
            spinner(c, edges[i] + 12);
        if (w >= 40 + pad)
            label(c, edges[i] + 9 + pad, 9, w - 32 - pad, 14, title, false, c->theme->foreground);
        if (i == selected)
            ciel_canvas_fill(c, edges[i] + 1, 3, w - 2, 2, c->theme->accent);
        if (w >= 24)
            ciel_canvas_text(c, edges[i + 1] - 16, 8, 8, "x", c->theme->muted);
    }
    ciel_canvas_button(c, edges[count] + 4, 4, 25, 23, "+", false);
}

static int inset(void)
{
    return ui.width > 490 ? ((int)ui.width - 448) / 2 : 16;
}

static void unavailable(ciel_canvas_t *c)
{
    const ciel_gui_theme_t *t = c->theme;
    int x = inset(), y = BAR + (visible() >= 260 ? 50 : 12);
    int w = (int)ui.width - 2 * x;
    const char *reason = tab->failure;
    bool local = tab->request[0] == '/';
    bool secure = strstr(reason, "TLS") || strstr(reason, "certificate");
    const char *title = local ? "File unavailable" : secure ? "Secure connection failed" :
        strstr(reason, "memory") || strstr(reason, "storage") ? "Not enough space" : "Page unavailable";
    ciel_canvas_fill(c, 0, BAR, ui.width, visible(), t->surface);
    ciel_canvas_icon(c, local ? "folder_open" : "network", x, y, 24);
    label(c, x + 34, y, w - 34, 24, title, true, t->foreground);
    label(c, x, y + 45, w, 16, tab->request, true, t->foreground);
    label(c, x, y + 73, w, 16, reason, false, t->danger);
    const char *hint = tab->posted ? "Return to the form to submit it again." :
        local ? "Check the file name and location." :
        secure ? "Check the address, system date and time." :
        strstr(reason, "memory") || strstr(reason, "storage") ? "Close other tabs and try again." :
        "Check the address and your network connection.";
    label(c, x, y + 99, w, 16, hint, false, t->muted);
    ciel_canvas_button(c, x, y + 141, 96, 29, tab->posted ? "Go back" : "Retry", false);
    ciel_canvas_button(c, x + 104, y + 141, 120, 29, "Edit address", false);
    ciel_canvas_button(c, x + 232, y + 141, 96, 29, tab->posted ? "Home" : "Go back", false);
}

static void format_bytes(char *out, size_t cap, uint32_t bytes)
{
    char num[16];
    if (bytes >= 1024 * 1024) {
        ciel_u32(num, bytes / (1024 * 1024));
        ciel_strlcpy(out, num, cap);
        size_t n = strlen(out);
        if (n + 6 < cap) {
            out[n++] = '.';
            out[n++] = '0' + ((bytes / (1024 * 102)) % 10);
            strcpy(out + n, " MiB");
        }
    } else if (bytes >= 1024) {
        ciel_u32(num, bytes / 1024);
        ciel_strlcpy(out, num, cap);
        if (strlen(out) + 5 < cap) strcat(out, " KiB");
    } else {
        ciel_u32(num, bytes);
        ciel_strlcpy(out, num, cap);
        if (strlen(out) + 3 < cap) strcat(out, " B");
    }
}

static void promote_downloads(void)
{
    for (int i = 0; i < count; i++) {
        tab_t *t = tabs[i];
        if (!t->loading || t->transfer.pid <= 0 || !t->transfer.job || !t->transfer.job->dl_ready)
            continue;
        if (t->file.pid > 0 || t->pending)
            continue;
        t->file = t->transfer;
        t->transfer = (transfer_t){ .stage = -1 };
        t->loading = false;
        t->direct = false;
        t->dl_prompted = false;
        t->dl_has_dest = false;
        t->dl_dest[0] = 0;
        tab_t *saved_tab = tab;
        tab = t;
        reset_address();
        if (!t->page)
            navigate("about:home", -1, false, NULL);
        tab = saved_tab;
        ui.dirty = true;
    }
}

static void download_status(const tab_t *t, char out[96])
{
    char got[24], tot[24];
    const fetch_t *j = t->file.job;
    format_bytes(got, sizeof(got), j ? j->size : 0);
    if (j && j->dl_paused) {
        ciel_strlcpy(out, "Download paused at ", 96);
        if (strlen(out) + strlen(got) + 28 < 96) {
            strcat(out, got);
            strcat(out, " - Choose destination");
        }
        return;
    }
    ciel_strlcpy(out, "Downloading ", 96);
    if (strlen(out) + strlen(got) + 24 < 96)
        strcat(out, got);
    if (j && j->content_length > 0) {
        format_bytes(tot, sizeof(tot), j->content_length);
        if (strlen(out) + strlen(tot) + 18 < 96) {
            strcat(out, " / ");
            strcat(out, tot);
        }
    }
    if (strlen(out) + 16 < 96)
        strcat(out, " (Esc to cancel)");
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    int w = v->width, h = v->height;
    const ciel_gui_theme_t *t = c->theme;
    page_t *page = tab->page;
    if (*tab->failure)
        unavailable(c);
    else if (page) {
        page_draw(page, c, tab->scroll, tab->focus);
        ciel_canvas_scrollbar(c, scrollbar());
    } else
        ciel_canvas_fill(c, 0, 0, w, h, t->surface);
    if (c->ty < BAR) {
        ciel_canvas_gradient(c, 0, STRIP, w, BAR - STRIP, t->panel_light, t->panel);
        strip(c);
        ciel_canvas_fill(c, 0, BAR - 1, w, 1, t->border);
        for (int i = 0; i < tools(); i++) {
            int x = 6 + i * 28;
            if (i == hot)
                ciel_canvas_button(c, x, STRIP + 6, 26, 26, NULL, false);
            ciel_canvas_icon(c, icons[i], x + 5, STRIP + 11, 16);
        }
        if (field().width > 16)
            ciel_canvas_input(c, field(), tab->address, &tab->edit, tab->editing);
        ciel_canvas_button(c, w - 49, STRIP + 6, 43, 26, busy(tab) && !tab->editing ? "Stop" : "Go", false);
    }
    if (c->ty + c->height > h - STATUS) {
        ciel_canvas_fill(c, 0, h - STATUS, w, STATUS, t->panel);
        ciel_canvas_fill(c, 0, h - STATUS, w, 1, t->border);
        char dl_msg[96];
        if (tab->file.pid)
            download_status(tab, dl_msg);
        const char *label = tab->loading ? tab->request : hot >= 0 ? hints[hot] : hover ? hover :
            tab->file.pid ? dl_msg : tab->error ? tab->error :
            *tab->notice ? tab->notice : tab->transfer.pid ? "Loading styles and images..." :
            *tab->failure ? "Page unavailable" : tab->focus ? tab->focus : !page ? "" : page->limited ? "Page truncated: layout limit" :
            page->partial ? "Some styles could not be loaded" : *page->title ? page->title : "Done";
        ciel_canvas_text(c, 8, h - 20, w - 24, label, label == tab->error ? t->danger : t->foreground);
    }
}

static const char *link_at(int x, int y)
{
    page_t *page = tab->page;
    if (!page || tab->loading || *tab->failure || y < BAR || y >= BAR + visible() || x >= page->width)
        return NULL;
    y += tab->scroll - BAR;
    x += page->pan;
    for (unsigned i = 0; i < page->count; i++) {
        box_t *b = &page->boxes[i];
        if (!b->link || x < b->x || y < b->y || y >= b->y + b->h)
            continue;
        int end = b->x + b->w;
        if (b->text && i + 1 < page->count && b[1].link == b->link && b[1].y == b->y)
            end = b[1].x;
        if (x < end)
            return b->link;
    }
    return NULL;
}

enum { NEW_TAB = 1, NEW_WINDOW, COPY_URL, COPY_TEXT, SAVE_LINK, SAVE_ASSET, QUICK_SAVE,
       COPY_ASSET, SAVE_PAGE, GO_BACK, REFRESH, LOAD_EXTERNAL };
static char context_url[URL_SIZE], context_asset[URL_SIZE], context_text[CIEL_CLIPBOARD_MAX];

static void popup_action(ciel_widget_view_t *view, unsigned id, void *ctx)
{
    (void)ctx;
    tab->error = hover = NULL;
    *tab->notice = 0;
    if (id == NEW_TAB)
        open_tab(context_url);
    else if (id == NEW_WINDOW) {
        int pid = ciel_app_launch("org.ciel.surftable", context_url);
        if (pid < 0) tab->error = ciel_launch_message(pid);
    } else if (id == COPY_URL || id == COPY_TEXT || id == COPY_ASSET) {
        const char *s = id == COPY_URL ? context_url : id == COPY_TEXT ? context_text : context_asset;
        if (ciel_clipboard_set(s, strlen(s), CIEL_CLIPBOARD_TEXT) < 0)
            tab->error = "Clipboard unavailable";
        else
            strcpy(tab->notice, "Copied to clipboard");
    } else if (id == LOAD_EXTERNAL) {
        if (tab->loading || !page_load_image(tab->page, &tab->transfer, context_asset))
            tab->error = "Cannot load external image";
    } else if (id == SAVE_PAGE)
        save_dialog(true);
    else if (id == GO_BACK || id == REFRESH)
        action(id == GO_BACK ? BACK : RELOAD);
    else
        download(id == SAVE_LINK ? context_url : context_asset, id == QUICK_SAVE);
    view->dirty = true;
}

static void context_menu(int x, int y)
{
    static ciel_popup_item_t menu[11];
    page_t *p = tab->page;
    if (!p || tab->loading || *tab->failure || y < BAR || y >= BAR + visible() || x >= p->width)
        return;
    int px = x + p->pan, py = y + tab->scroll - BAR;
    const char *link = link_at(x, y);
    *context_text = *context_asset = 0;
    unsigned n = 0;
    if (link && resolve(p->source.url, link, context_url)) {
        menu[n++] = (ciel_popup_item_t){"Open link in new tab", "new", NEW_TAB};
        menu[n++] = (ciel_popup_item_t){"Open link in new window", "network", NEW_WINDOW};
        menu[n++] = (ciel_popup_item_t){"Copy link address", "copy", COPY_URL};
        menu[n++] = (ciel_popup_item_t){"Save link as...", "save", SAVE_LINK};
    }
    /* Snapshot targets: a stylesheet or image can finish while the menu is open. */
    bool external = false;
    size_t used = 0;
    for (unsigned i = 0; i < p->count; i++) {
        const box_t *b = p->boxes + i;
        bool hit = px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h;
        if (hit && b->external && p->external[b->external-1]) {
            strcpy(context_asset, p->external[b->external-1]);
            external = true;
        } else if (hit && b->media)
            strcpy(context_asset, b->media->url);
        else if (hit && b->image && !b->tiled)
            strcpy(context_asset, p->image_urls[b->image - p->images]);
        if (!b->text || !(link ? b->link == link : hit))
            continue;
        size_t len = strlen(b->text);
        if (used + len + 2 > sizeof(context_text)) break;
        if (used) context_text[used++] = ' ';
        strcpy(context_text + used, b->text);
        used += len;
    }
    if (external)
        menu[n++] = (ciel_popup_item_t){"Load external image", "network", LOAD_EXTERNAL};
    if (*context_text)
        menu[n++] = (ciel_popup_item_t){"Copy text", "copy", COPY_TEXT};
    if (*context_asset) {
        menu[n++] = (ciel_popup_item_t){"Save to Downloads", "save", QUICK_SAVE};
        menu[n++] = (ciel_popup_item_t){"Save media as...", "save", SAVE_ASSET};
        menu[n++] = (ciel_popup_item_t){"Copy media address", "copy", COPY_ASSET};
    }
    if (!n) {
        menu[n++] = (ciel_popup_item_t){"Back", "back", GO_BACK};
        menu[n++] = (ciel_popup_item_t){"Reload", "refresh", REFRESH};
    }
    menu[n++] = (ciel_popup_item_t){"Save page as...  Ctrl+S", "save", SAVE_PAGE};
    ciel_widget_popup(&ui, x, y, menu, n);
}

static void select_link(bool reverse)
{
    page_t *page = tab->page;
    const char *focus = tab->focus;
    int scroll = tab->scroll;
    if (!page || !page->count)
        return;
    int n = page->count, step = reverse ? -1 : 1;
    int i = reverse ? n - 1 : 0;
    if (focus || page->active || page->focused_media) {
        while (i >= 0 && i < n && !(focus && page->boxes[i].link == focus) &&
               !(page->focused_media && page->boxes[i].media == page->focused_media) &&
               !(page->active && page->boxes[i].control == page->active))
            i += step;
        i = (i + step + n) % n;
    }
    for (int j = 0; j < n; j++, i = (i + step + n) % n) {
        box_t *b = &page->boxes[i];
        if ((!b->link || b->link == focus) && !form_enabled(b->control) && !b->media)
            continue;
        tab->focus = b->link;
        page->active = b->control;
        page->focused_media = b->media;
        if (b->x < page->pan)
            page->pan = b->x;
        else if (b->x + b->w > page->pan + page->width && b->w <= page->width)
            page->pan = b->x + b->w - page->width;
        hover = tab->error = NULL;
        if (b->y < scroll || b->y + b->h > scroll + visible())
            move(b->y - 8);
        ui.dirty = true;
        return;
    }
}

static bool handle_control(const ciel_gui_event_t *e)
{
    page_t *page = tab->page;
    if (!page || tab->editing || tab->loading || *tab->failure)
        return false;
    bool key = e->type == CIEL_GUI_KEY;
    if (!key && (e->y < BAR || e->y >= BAR + visible()))
        return false;
    for (unsigned i = 0; i < page->count; i++) {
        box_t *b = &page->boxes[i];
        int y = b->y + BAR - tab->scroll;
        int x = b->x - page->pan;
        if (b->media && (key ? page->focused_media == b->media &&
            (e->code == CIEL_KEY_ENTER || e->ch == ' ') :
            e->x >= x && e->x < x + b->w && e->y >= y && e->y < y + b->h)) {
            tab->focus = hover = tab->error = NULL;
            page->active = NULL;
            page->focused_media = b->media;
            player_event(b->media, key || e->y < y + b->h - 32 ? 0 : e->x - x, b->w);
            ui.dirty = true;
            return true;
        }
        if (!b->control || (key ? b->control != page->active :
            e->x < x || e->x >= x + b->w || e->y < y || e->y >= y + b->h))
            continue;
        tab->focus = hover = tab->error = NULL;
        page->active = b->control;
        page->focused_media = NULL;
        ui.dirty = true;
        return form_event(page, b->control, (ciel_box_t){x, y, b->w, b->h}, e);
    }
    return false;
}

static void key(const ciel_gui_event_t *e)
{
    bool ctrl = e->mods & CIEL_MOD_CTRL;
    unsigned ch = e->ch | 32;
    page_t *page = tab->page;
    int scroll = tab->scroll;
    if (ctrl && ch == 't')
        open_tab("about:home");
    else if (ctrl && ch == 's')
        save_dialog(true);
    else if (ctrl && ch == 'w')
        close_tab(selected);
    else if (ctrl && e->code == CIEL_KEY_TAB)
        select_tab((selected + ((e->mods & CIEL_MOD_SHIFT) ? count - 1 : 1)) % count);
    else if (ctrl && ch == 'l')
        edit_address();
    else if (ctrl && ch == 'k' && page && !tab->loading && !*tab->failure) {
        for (unsigned i = 0; i < page->count; i++) {
            box_t *b = page->boxes + i;
            if (form_editable(b->control)) {
                reset_address();
                tab->focus = hover = tab->error = NULL;
                page->active = b->control;
                page->focused_media = NULL;
                if (b->y < scroll || b->y + b->h > scroll + visible())
                    move(b->y - visible() / 2);
                ui.dirty = true;
                break;
            }
        }
    } else if (ctrl && ch == 'o')
        action(OPEN);
    else if (e->code == CIEL_KEY_F5 || (ctrl && ch == 'r'))
        action(RELOAD);
    else if (ctrl && (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT))
        action(e->code == CIEL_KEY_LEFT ? BACK : FORWARD);
    else if (e->code == CIEL_KEY_ESCAPE) {
        stop();
        if (page) {
            page->active = NULL;
            page->focused_media = NULL;
        }
        tab->focus = hover = tab->error = NULL;
        ui.dirty = true;
    } else if (tab->editing && e->code != CIEL_KEY_TAB) {
        if (e->code == CIEL_KEY_ENTER)
            visit(NULL, tab->address);
        else if (ciel_input_event(&tab->edit, field(), tab->address, sizeof(tab->address), e))
            ui.dirty_header = BAR;
    } else if (tab->loading) {
        if (e->code == CIEL_KEY_BACKSPACE)
            action(BACK);
    } else if (*tab->failure) {
        if (e->code == CIEL_KEY_ENTER)
            action(RELOAD);
        else if (e->code == CIEL_KEY_BACKSPACE)
            action(BACK);
        else if (e->code == CIEL_KEY_TAB)
            edit_address();
    } else if (e->code == CIEL_KEY_TAB) {
        if (tab->editing)
            reset_address();
        select_link(e->mods & CIEL_MOD_SHIFT);
        ui.dirty_header = BAR;
    } else if (handle_control(e))
        return;
    else if (e->code == CIEL_KEY_ENTER && tab->focus && page)
        visit(page->source.url, tab->focus);
    else if (e->code == CIEL_KEY_BACKSPACE)
        action(BACK);
    else if (page && (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT)) {
        int pan = page->pan + (e->code == CIEL_KEY_LEFT ? -64 : 64);
        int max = page->extent - page->width;
        page->pan = pan < 0 ? 0 : pan > max ? max : pan;
        ui.dirty = true;
    } else if (e->code == CIEL_KEY_UP || e->code == CIEL_KEY_DOWN)
        move(scroll + (e->code == CIEL_KEY_UP ? -24 : 24));
    else if (e->code == CIEL_KEY_PAGEUP || e->code == CIEL_KEY_PAGEDOWN || e->ch == ' ')
        move(scroll + (e->code == CIEL_KEY_PAGEUP ? -1 : 1) * (visible() - 16));
    else if (e->code == CIEL_KEY_HOME || e->code == CIEL_KEY_END)
        move(page && e->code == CIEL_KEY_END ? page->height : 0);
}

static void mouse(const ciel_gui_event_t *e)
{
    page_t *page = tab->page;
    int x = e->x, y = e->y;
    int tool = x >= 6 && x < field().x && y >= STRIP + 6 && y < STRIP + 32 ? (x - 6) / 28 : -1;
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
        if (!*tab->failure)
            move(tab->scroll - (int)e->ch * 48);
        return;
    }
    if (dragging) {
        dragging = e->mods & CIEL_GUI_MOUSE_LEFT;
        if (dragging)
            move(ciel_scrollbar_position(scrollbar(), y));
        return;
    }
    if (y < STRIP && x >= 4 && (e->code & CIEL_GUI_MOUSE_LEFT)) {
        int w = tab_width(), index = (x - 4) / w;
        if (index < count) {
            if (w >= 24 && (x - 4) % w >= w - 21)
                close_tab(index);
            else
                select_tab(index);
        } else if (x >= 8 + count * w && x < 33 + count * w)
            open_tab("about:home");
        return;
    }
    if (ciel_input_event(&tab->edit, field(), tab->address, sizeof(tab->address), e)) {
        if (tab->loading) {
            load_cancel(&tab->transfer);
            tab->loading = false;
        }
        tab->editing = true;
        if (page)
            page->active = NULL;
        ui.dirty = true;
        return;
    }
    if (e->code & CIEL_GUI_MOUSE_RIGHT) {
        context_menu(x, y);
        return;
    }
    if (!(e->code & CIEL_GUI_MOUSE_LEFT))
        return;
    if (tool >= 0)
        action(tool);
    else if (y >= STRIP + 6 && y < STRIP + 32 && x >= (int)ui.width - 49) {
        if (busy(tab) && !tab->editing)
            stop();
        else
            visit(NULL, tab->address);
    } else if (y >= BAR && y < BAR + visible()) {
        if (*tab->failure) {
            int dy = y - BAR - (visible() >= 260 ? 50 : 12) - 141, dx = x - inset();
            if (dy >= 0 && dy < 29 && dx >= 0) {
                if (dx < 96) action(RELOAD);
                else if (dx >= 104 && dx < 224) edit_address();
                else if (dx >= 232 && dx < 328) action(tab->posted ? HOME : BACK);
            }
            return;
        }
        if (tab->editing)
            reset_address();
        if (handle_control(e))
            return;
        if (page) {
            page->active = NULL;
            page->focused_media = NULL;
        }
        tab->focus = NULL;
        ui.dirty = true;
        const char *link = link_at(x, y);
        if (x >= (int)ui.width - TRACK) {
            dragging = true;
            move(ciel_scrollbar_position(scrollbar(), y));
        } else if (link) {
            if (CIEL_MOUSE_KEYS(e->mods) & CIEL_MOD_CTRL) {
                char url[URL_SIZE];
                if (resolve(page->source.url, link, url))
                    open_tab(url);
            } else
                visit(page->source.url, link);
        }
    }
}

int main(int argc, char **argv)
{
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Surftable", roomy ? 800 : 668, roomy ? 540 : 476) < 0)
        return 1;
    ui.on_layout = layout;
    ui.on_paint = paint;
    ui.on_action = popup_action;
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    reader_open();
    if (!open_tab(argc > 1 ? argv[1] : "about:home")) {
        ciel_widget_close(&ui);
        return 1;
    }
    ciel_gui_event_t e;
    unsigned interval = 0;
    while (!closing) {
        promote_downloads();
        bool dl_ready = tab->file.pid > 0 && tab->file.job && tab->file.job->dl_ready &&
                        !tab->dl_prompted && !tab->direct;
        if ((tab->pending || dl_ready) && !picker.pid && !ui.popup.count)
            save_dialog(false);
        unsigned next = 0;
        for (int i = 0; i < count; i++)
            if (busy(tabs[i]))
                next = 100;
        if (player_active())
            next = 40;
        if (interval != next)
            ciel_gui_timer(ui.handle, interval = next);
        if (ciel_widget_pump(&ui, &e) != 1 || e.type == CIEL_GUI_CLOSE)
            break;
        if (e.type == CIEL_GUI_TIMER) {
            promote_downloads();
            media_t *changed = player_tick();
            if (changed && tab->page && !*tab->failure)
                for (unsigned j = 0; j < tab->page->count; j++) {
                    box_t *b = tab->page->boxes + j;
                    if (b->media == changed)
                        ciel_widget_invalidate(&ui, b->x - tab->page->pan, BAR + b->y - tab->scroll, b->w, b->h);
                }
            phase++;
            for (int i = 0; i < count; i++)
                if (busy(tabs[i]))
                    ciel_widget_invalidate(&ui, 8 + i * tab_width(), 8, 16, 16);
            if (tab->file.pid > 0)
                ui.dirty_footer = STATUS;
            continue;
        }
        if (e.type == CIEL_GUI_CHILD_EXIT) {
            if (player_complete(e.code)) {
                ui.dirty = true;
                continue;
            }
            for (int i = 0; i < count; i++) {
                if (tabs[i]->file.pid == (int)e.code) {
                    tab = tabs[i];
                    resource_t result;
                    int state = load_poll(&tab->file, &result);
                    if (state > 0)
                        offer_file(&result, tab->direct);
                    else if (state < 0) {
                        if (picker.pid && picker_tab == tab && !saving_page) {
                            ciel_portal_cancel(&picker);
                            picker_tab = NULL;
                        }
                        discard_download(tab);
                        tab->error = tab->file.error;
                    }
                    tab = tabs[selected];
                    ui.dirty = true;
                    break;
                }
                if (tabs[i]->transfer.pid == (int)e.code) {
                    tab = tabs[i];
                    complete();
                    tab = tabs[selected];
                    break;
                }
            }
            if (!picker.pid || picker.pid != (int)e.code)
                continue;
        }
        if (picker.pid) {
            bool save = picker.mode == CIEL_FILE_SAVE;
            int choice = ciel_portal_poll(&picker);
            if (choice == CIEL_DIALOG_WAIT)
                continue;
            tab_t *target_tab = picker_tab ? picker_tab : tab;
            picker_tab = NULL;
            tab_t *saved_cur = tab;
            tab = target_tab;
            char path[CIEL_PATH_MAX];
            if (choice == CIEL_DIALOG_ACCEPT && !ciel_portal_result(&picker, 0, path, sizeof(path))) {
                if (save) {
                    if (saving_page) {
                        saved(&tab->page->source, path);
                    } else if (tab->pending) {
                        saved(tab->pending, path);
                        discard_download(tab);
                    } else if (tab->file.pid > 0 && tab->file.job) {
                        if (ciel_file_current(path, -1) != 1) {
                            tab->error = "Choose a different name: destination exists or is unavailable";
                            load_cancel(&tab->file);
                            discard_download(tab);
                        } else {
                            ciel_strlcpy(tab->dl_dest, path, sizeof(tab->dl_dest));
                            tab->dl_has_dest = true;
                            tab->file.job->dl_decision = DL_DECISION_SAVE;
                        }
                    }
                } else {
                    visit(NULL, path);
                }
            } else {
                if (choice < 0)
                    tab->error = "Could not choose the file";
                if (save && !saving_page) {
                    if (tab->file.pid > 0)
                        load_cancel(&tab->file);
                    discard_download(tab);
                }
            }
            tab = saved_cur;
            ui.dirty = true;
            continue;
        }
        if (ciel_input_popup(&ui, &e, field(), &tab->edit, tab->address, sizeof(tab->address)))
            continue;
        if (ui.popup.count && ciel_widget_event(&ui, &e))
            continue;
        if (e.type == CIEL_GUI_KEY)
            key(&e);
        else if (e.type == CIEL_GUI_MOUSE || e.type == CIEL_GUI_HOVER)
            mouse(&e);
        else if (e.type == CIEL_GUI_BLUR)
            dragging = tab->edit.dragging = false;
        else
            ciel_widget_event(&ui, &e);
    }
    if (picker.pid)
        ciel_portal_cancel(&picker);
    while (count)
        close_tab(count - 1);
    ciel_widget_close(&ui);
    return 0;
}
