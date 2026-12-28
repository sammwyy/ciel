#include "archiver.h"
#include <ciel/crypto.h>
#include <ciel/string.h>
#include <ciel/text.h>
#include <stdlib.h>
#include <string.h>
#include <zip.h>

static ciel_widget_view_t ui;
static archiver_t app;
static ciel_file_portal_t picker;
static int pick_kind = PICK_NONE;
static bool closing;
static unsigned last_click = ARCH_MAX_ENTRIES + 1;
static uint32_t last_click_ms;
static int export_ticket;

#define ITEM(text, id) {.label = text, .action = ACT_##id}
static ciel_menu_item_t files[] = {
    ITEM("Open...          Ctrl+O", OPEN),
    ITEM("New archive      Ctrl+N", NEW),
    ITEM("Save as...       Ctrl+S", SAVE),
    ITEM("Close             Alt+F4", CLOSE)
};
static ciel_menu_item_t actions[] = {
    ITEM("Add files...       Ctrl+A", ADD_FILES),
    ITEM("Add folder...", ADD_FOLDER),
    ITEM("Remove                Del", REMOVE),
    ITEM("ZIP password...    Ctrl+P", LOCK),
    ITEM("Extract selected...", EXTRACT_SEL),
    ITEM("Extract all...     Ctrl+E", EXTRACT_ALL)
};
static ciel_menu_item_t views[] = {
    ITEM("Parent folder   Backspace", UP),
    ITEM("Flat view          Ctrl+L", FLAT),
    ITEM("Sort by name", SORT_NAME),
    ITEM("Sort by size", SORT_SIZE),
    ITEM("Sort by type", SORT_TYPE),
    ITEM("Sort by path", SORT_PATH),
    ITEM("Reload                 F5", RELOAD)
};
#undef ITEM

static ciel_menu_item_t choices[ARCH_FMT_COUNT];
enum { ZIP_MENU = 3, TAR_MENU, SINGLE_MENU };
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", files), CIEL_MENU("Actions", actions), CIEL_MENU("View", views),
    [ZIP_MENU] = {"ZIP", choices + ARCH_FMT_ZIP, ARCH_FMT_TAR - ARCH_FMT_ZIP},
    [TAR_MENU] = {"TAR", choices + ARCH_FMT_TAR, ARCH_FMT_GZ - ARCH_FMT_TAR},
    [SINGLE_MENU] = {"Single file", choices + ARCH_FMT_GZ, ARCH_FMT_COUNT - ARCH_FMT_GZ}
};

static void update_menus(void)
{
    bool opened = !app.creating && app.format != ARCH_FMT_NONE;
    bool selected = app.selected < app.row_count && !app.rows[app.selected].parent_link;
    bool single = app.creating && app.format >= ARCH_FMT_GZ;
    files[2].disabled = !app.creating || !app.entry_count;
    actions[0].disabled = opened || (single && app.entry_count);
    actions[1].disabled = opened || single;
    actions[2].disabled = !app.creating || !selected;
    actions[3].disabled = !app.creating || app.format >= ARCH_FMT_TAR;
    actions[3].checked = app.creating && *app.password;
    actions[4].disabled = !opened || !selected;
    actions[5].disabled = !opened || !app.entry_count;
    views[0].disabled = app.flat || !*app.subdir;
    views[1].checked = app.flat;
    for (int i = 0; i < COL_END; i++)
        views[2 + i].checked = app.sort == i;
    views[6].disabled = !opened;

    if (app.creating) {
        bool multi = app.entry_count > 1 || (app.entry_count && app.entries[0].dir);
        for (int i = ARCH_FMT_ZIP; i < ARCH_FMT_COUNT; i++) {
            choices[i] = (ciel_menu_item_t){
                .label = arch_format_name(i, true), .action = ACT_FORMAT + i,
                .checked = app.format == i, .disabled = multi && i >= ARCH_FMT_GZ
            };
        }
    }
    int count = app.creating ? SINGLE_MENU + 1 : ZIP_MENU;
    if (ui.menu.count != count)
        ciel_widget_menus(&ui, menus, count);
}

static struct {
    int kind;
    bool wrong;
    char path[CIEL_PATH_MAX];
    char draft[sizeof(app.password)];
    ciel_input_edit_t edit;
} prompt;

static void request_password(int kind, const char *path, bool wrong)
{
    prompt.kind = kind;
    prompt.wrong = wrong;
    if (path && path != prompt.path)
        ciel_strlcpy(prompt.path, path, sizeof(prompt.path));
    ciel_secret_clear(prompt.draft, sizeof(prompt.draft));
    ciel_input_begin(&prompt.edit, prompt.draft, false);
    ui.dirty = true;
}

static void perform(int kind, const char *path, bool reuse)
{
    int rc;
    if (kind == PICK_OPEN) {
        rc = arch_open(&app, path, reuse);
    } else {
        bool selected = kind == PICK_EXTRACT_SEL || kind == PICK_DROP;
        if (selected && app.selected >= app.row_count)
            return;
        const arch_row_t *row = selected ? &app.rows[app.selected] : NULL;
        rc = arch_extract(&app, path, row ? row->full_path : NULL, row && row->dir, kind != PICK_DROP);
    }
    if (rc == ZIP_ERR_PASSWORD || rc == ZIP_ERR_BAD_PASSWORD) {
        ciel_secret_clear(app.password, sizeof(app.password));
        request_password(kind, path, rc == ZIP_ERR_BAD_PASSWORD);
    }
}

static ciel_dialog_t password_dialog(void)
{
    int w = ui.width < 362 ? (int)ui.width - 12 : 350;
    ciel_box_t b = {((int)ui.width - w) / 2, ((int)ui.height - 140) / 2, w, 140};
    bool create = prompt.kind == PICK_SAVE;
    return (ciel_dialog_t){b, create ? "ZIP password - AES-256" : "Encrypted ZIP",
                           create ? "Apply" : "Unlock", "Cancel"};
}

static ciel_box_t password_field(ciel_box_t b)
{
    return (ciel_box_t){b.x + 12, b.y + 58, b.width - 24, 26};
}

static void paint_password(ciel_canvas_t *c)
{
    ciel_dialog_t d = password_dialog();
    ciel_canvas_dialog(c, d);
    const char *hint = prompt.wrong ? "Incorrect password. Try again." :
        prompt.kind == PICK_SAVE ? "Leave empty to remove the password." : "Enter the archive password.";
    ciel_canvas_text(c, d.box.x + 12, d.box.y + 33, d.box.width - 24, hint,
                     prompt.wrong ? c->theme->danger : c->theme->foreground);
    char mask[sizeof(prompt.draft)];
    unsigned n = ciel_utf8_cells(prompt.draft, strlen(prompt.draft));
    memset(mask, '*', n);
    mask[n] = 0;
    ciel_input_edit_t edit = {
        .caret = ciel_utf8_cells(prompt.draft, prompt.edit.caret),
        .anchor = ciel_utf8_cells(prompt.draft, prompt.edit.anchor)
    };
    ciel_canvas_input(c, password_field(d.box), mask, &edit, true);
}

static void password_event(const ciel_gui_event_t *e)
{
    ciel_dialog_t d = password_dialog();
    int choice = e->type == CIEL_GUI_KEY && e->code == CIEL_KEY_ENTER ?
                 CIEL_DIALOG_ACCEPT : ciel_dialog_event(d, e);
    if (choice == CIEL_DIALOG_WAIT) {
        /* No copy/cut or plaintext clipboard scratch buffers. */
        if (!(e->type == CIEL_GUI_KEY && (e->mods & CIEL_MOD_CTRL) && (e->ch | 32) != 'a'))
            ciel_input_event(&prompt.edit, password_field(d.box), prompt.draft, sizeof(prompt.draft), e);
        ui.dirty = true;
        return;
    }
    int kind = prompt.kind;
    prompt.kind = PICK_NONE;
    if (choice == CIEL_DIALOG_ACCEPT) {
        ciel_secret_clear(app.password, sizeof(app.password));
        ciel_strlcpy(app.password, prompt.draft, sizeof(app.password));
    }
    ciel_secret_clear(prompt.draft, sizeof(prompt.draft));
    if (choice == CIEL_DIALOG_ACCEPT && kind != PICK_SAVE)
        perform(kind, prompt.path, true);
    else if (kind == PICK_OPEN)
        arch_clear(&app);
    ui.dirty = true;
}

static uint32_t now_ms(void)
{
    ciel_system_info_t info;
    return ciel_sysinfo(&info) == 0 ? info.uptime_ms : 0;
}

static int visible_rows(void)
{
    int n = ((int)ui.height - ARCH_STATUS_H - ARCH_LIST_Y) / ARCH_ROW_H;
    return n > 0 ? n : 1;
}

static void ensure_visible(void)
{
    unsigned vis = (unsigned)visible_rows();
    if (app.selected < app.scroll)
        app.scroll = app.selected;
    else if (app.selected >= app.scroll + vis)
        app.scroll = app.selected - vis + 1;
    if (app.row_count <= vis)
        app.scroll = 0;
    else if (app.scroll > app.row_count - vis)
        app.scroll = app.row_count - vis;
}

static void go_up(void)
{
    if (app.flat || !*app.subdir)
        return;
    char *slash = strrchr(app.subdir, '/');
    if (slash)
        *slash = 0;
    else
        app.subdir[0] = 0;
    app.selected = 0;
    app.scroll = 0;
    arch_rebuild_rows(&app);
}

static void activate_row(unsigned idx)
{
    if (idx >= app.row_count)
        return;
    const arch_row_t *r = &app.rows[idx];
    if (r->parent_link) {
        go_up();
        return;
    }
    if (r->dir && !app.flat) {
        ciel_strlcpy(app.subdir, r->full_path, sizeof(app.subdir));
        app.selected = 0;
        app.scroll = 0;
        arch_rebuild_rows(&app);
    }
}

static void toggle_sort(int col)
{
    if (app.sort == col)
        app.descending = !app.descending;
    else {
        app.sort = col;
        app.descending = false;
    }
    arch_rebuild_rows(&app);
}

static void start_portal(int kind, unsigned mode, const char *filter, const char *suggested)
{
    if (picker.pid)
        return;
    const char *doc = (!app.creating && *app.archive_path) ? app.archive_path : NULL;
    int rc;
    if (mode == CIEL_FILE_SAVE && suggested) {
        char dir[CIEL_PATH_MAX];
        if (ciel_path(CIEL_PATH_DOCUMENTS, NULL, dir, sizeof(dir)) < 0)
            ciel_strlcpy(dir, "/", sizeof(dir));
        rc = ciel_portal_open(&picker, mode, dir, filter, suggested);
    } else {
        rc = ciel_portal_beside(&picker, mode, doc, CIEL_PATH_DOCUMENTS, filter);
    }
    if (rc < 0) {
        ciel_strlcpy(app.status, "Could not open file dialog", sizeof(app.status));
        app.status_error = true;
    } else {
        pick_kind = kind;
    }
}

static void handle_action(ciel_widget_view_t *view, unsigned id, void *ctx)
{
    (void)ctx;
    switch (id) {
    case ACT_OPEN:
        start_portal(PICK_OPEN, CIEL_FILE_OPEN, "zip,tar,tgz,gz,bz2,tbz2,xz,txz,lzma,zst", NULL);
        break;
    case ACT_NEW:
        arch_start_new(&app, ARCH_FMT_ZIP);
        break;
    case ACT_LOCK:
        if (app.creating && app.format < ARCH_FMT_TAR)
            request_password(PICK_SAVE, NULL, false);
        break;
    case ACT_ADD_FILES:
        if (actions[0].disabled)
            break;
        if (!app.creating)
            arch_start_new(&app, ARCH_FMT_ZIP);
        start_portal(PICK_ADD_FILES, app.format >= ARCH_FMT_GZ ? CIEL_FILE_OPEN : CIEL_FILE_MULTI, NULL, NULL);
        break;
    case ACT_ADD_FOLDER:
        if (actions[1].disabled)
            break;
        if (!app.creating)
            arch_start_new(&app, ARCH_FMT_ZIP);
        start_portal(PICK_ADD_FOLDER, CIEL_FILE_FOLDER, NULL, NULL);
        break;
    case ACT_REMOVE:
        arch_remove_selected(&app);
        break;
    case ACT_SAVE:
        if (app.creating && app.entry_count) {
            char name[CIEL_NAME_MAX];
            const char *filter = arch_suggest(&app, name);
            start_portal(PICK_SAVE, CIEL_FILE_SAVE, filter, name);
        }
        break;
    case ACT_EXTRACT_ALL:
        if (!app.creating && app.format != ARCH_FMT_NONE)
            start_portal(PICK_EXTRACT_ALL, CIEL_FILE_FOLDER, NULL, NULL);
        break;
    case ACT_EXTRACT_SEL:
        if (!app.creating && app.format != ARCH_FMT_NONE &&
            app.selected < app.row_count && !app.rows[app.selected].parent_link)
            start_portal(PICK_EXTRACT_SEL, CIEL_FILE_FOLDER, NULL, NULL);
        break;
    case ACT_RELOAD:
        if (!app.creating && *app.archive_path) {
            char copy[CIEL_PATH_MAX];
            ciel_strlcpy(copy, app.archive_path, sizeof(copy));
            perform(PICK_OPEN, copy, true);
        }
        break;
    case ACT_UP:
        go_up();
        break;
    case ACT_ENTER:
        activate_row(app.selected);
        break;
    case ACT_FLAT:
        app.flat = !app.flat;
        app.selected = 0;
        app.scroll = 0;
        arch_rebuild_rows(&app);
        break;
    case ACT_SORT_NAME:
    case ACT_SORT_SIZE:
    case ACT_SORT_TYPE:
    case ACT_SORT_PATH:
        toggle_sort(id - ACT_SORT_NAME);
        break;
    case ACT_CLOSE:
        closing = true;
        break;
    default:
        if (app.creating && id > ACT_FORMAT && id < ACT_FORMAT + ARCH_FMT_COUNT)
            arch_choose(&app, id - ACT_FORMAT);
        break;
    }
    ensure_visible();
    view->dirty = true;
}

static void finish_portal(int choice)
{
    int kind = pick_kind;
    pick_kind = PICK_NONE;
    if (choice == CIEL_DIALOG_ACCEPT) {
        char path[CIEL_PATH_MAX];
        if (kind == PICK_OPEN) {
            if (!ciel_portal_result(&picker, 0, path, sizeof(path)))
                perform(kind, path, false);
        } else if (kind == PICK_ADD_FILES) {
            unsigned n = picker.selection.picked;
            for (unsigned i = 0; i < n; i++)
                if (!ciel_portal_result(&picker, i, path, sizeof(path)))
                    arch_add_file(&app, path);
        } else if (kind == PICK_ADD_FOLDER) {
            if (!ciel_portal_result(&picker, 0, path, sizeof(path)))
                arch_add_folder(&app, path);
        } else if (kind == PICK_SAVE) {
            if (!ciel_portal_result(&picker, 0, path, sizeof(path)))
                arch_save(&app, path);
        } else if (kind == PICK_EXTRACT_ALL || (kind == PICK_EXTRACT_SEL && app.selected < app.row_count)) {
            if (!ciel_portal_result(&picker, 0, path, sizeof(path)))
                perform(kind, path, true);
        }
    } else if (choice < 0) {
        ciel_strlcpy(app.status, "File dialog failed", sizeof(app.status));
        app.status_error = true;
    }
    ensure_visible();
    ui.dirty = true;
}

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas, void *ctx)
{
    (void)view; (void)ctx;
    arch_paint(canvas, &app);
    if (prompt.kind)
        paint_password(canvas);
}

static void handle_key(const ciel_gui_event_t *ev)
{
    bool ctrl = (ev->mods & CIEL_MOD_CTRL) != 0;
    unsigned lower = ev->ch | 32u;
    if (ctrl) {
        if (lower == 'o') { handle_action(&ui, ACT_OPEN, NULL); return; }
        if (lower == 'n') { handle_action(&ui, ACT_NEW, NULL); return; }
        if (lower == 'a') { handle_action(&ui, ACT_ADD_FILES, NULL); return; }
        if (lower == 's') { handle_action(&ui, ACT_SAVE, NULL); return; }
        if (lower == 'p') { handle_action(&ui, ACT_LOCK, NULL); return; }
        if (lower == 'f' && app.creating) {
            int group = app.format < ARCH_FMT_TAR ? ZIP_MENU : app.format < ARCH_FMT_GZ ? TAR_MENU : SINGLE_MENU;
            ui.menu.open = group;
            ui.menu.item = &choices[app.format] - menus[group].items;
            ui.dirty = true;
            return;
        }
        if (lower == 'e') { handle_action(&ui, ACT_EXTRACT_ALL, NULL); return; }
        if (lower == 'l') { handle_action(&ui, ACT_FLAT, NULL); return; }
    }
    if (ev->code == CIEL_KEY_F5) {
        handle_action(&ui, ACT_RELOAD, NULL);
        return;
    }
    if (ev->code == CIEL_KEY_BACKSPACE) {
        handle_action(&ui, ACT_UP, NULL);
        return;
    }
    if (ev->code == CIEL_KEY_DELETE && app.creating) {
        handle_action(&ui, ACT_REMOVE, NULL);
        return;
    }
    if (ev->code == CIEL_KEY_ENTER) {
        activate_row(app.selected);
        ensure_visible();
        ui.dirty = true;
        return;
    }
    if (!app.row_count)
        return;
    unsigned vis = (unsigned)visible_rows();
    unsigned prev = app.selected;
    if (ev->code == CIEL_KEY_UP && app.selected > 0)
        app.selected--;
    else if (ev->code == CIEL_KEY_DOWN && app.selected + 1 < app.row_count)
        app.selected++;
    else if (ev->code == CIEL_KEY_PAGEUP)
        app.selected = app.selected > vis ? app.selected - vis : 0;
    else if (ev->code == CIEL_KEY_PAGEDOWN)
        app.selected = app.selected + vis < app.row_count ? app.selected + vis : app.row_count - 1;
    else if (ev->code == CIEL_KEY_HOME)
        app.selected = 0;
    else if (ev->code == CIEL_KEY_END)
        app.selected = app.row_count - 1;
    if (app.selected != prev) {
        ensure_visible();
        ui.dirty = true;
    }
}

static void receive_drop(const ciel_gui_event_t *e)
{
    if (prompt.kind || picker.pid || ui.menu.open >= 0 || ui.popup.count) {
        ciel_gui_drag_cancel(ui.handle, e->code);
        return;
    }
    ui.dirty = true;
    last_click = ARCH_MAX_ENTRIES + 1;
    if (e->type == CIEL_GUI_DRAG_SAVE) {
        char folder[CIEL_PATH_MAX];
        if (export_ticket > 0 && e->code == (unsigned)export_ticket &&
            ciel_gui_drop_read(ui.handle, e->code, folder, sizeof(folder)) > 0)
            perform(PICK_DROP, folder, true);
        export_ticket = 0;
        return;
    }
    if (e->y < ARCH_LIST_Y || e->y >= (int)ui.height - ARCH_STATUS_H || e->x >= (int)ui.width - ARCH_TRACK) {
        ciel_gui_drag_cancel(ui.handle, e->code);
        return;
    }
    if (!app.creating && app.format != ARCH_FMT_NONE) {
        ciel_gui_drag_cancel(ui.handle, e->code);
        ciel_strlcpy(app.status, "Use File > New archive before adding files", sizeof(app.status));
        app.status_error = true;
        return;
    }
    char paths[CIEL_DROP_MAX];
    int bytes = ciel_gui_drop_read(ui.handle, e->code, paths, sizeof(paths));
    if (bytes <= 0)
        return;
    if (!app.creating)
        arch_start_new(&app, ARCH_FMT_ZIP);
    if (app.format >= ARCH_FMT_GZ && strlen(paths) + 1 != (unsigned)bytes) {
        ciel_strlcpy(app.status, "Drop one file for this format", sizeof(app.status));
        app.status_error = true;
        return;
    }
    for (int at = 0; at < bytes; at += strlen(paths + at) + 1) {
        ciel_dirent_t entry;
        const char *path = paths + at;
        bool dir = ciel_stat(path, &entry) == 1 && entry.type == CIEL_DIRENT_DIR;
        if (dir ? arch_add_folder(&app, path) : arch_add_file(&app, path))
            break;
    }
    ensure_visible();
}

static void context_menu(int x, int y, int hit)
{
    static ciel_popup_item_t items[6];
    unsigned n = 0;
    last_click = ARCH_MAX_ENTRIES + 1;
    const arch_row_t *row = NULL;
    if (hit >= 0 && (unsigned)hit < app.row_count) {
        app.selected = hit;
        row = &app.rows[hit];
        if (row->dir && !app.flat)
            items[n++] = (ciel_popup_item_t){row->parent_link ? "Parent folder" : "Open folder",
                                             row->parent_link ? "up" : "folder_open", ACT_ENTER};
    }
    if (app.creating) {
        if (row && !row->parent_link)
            items[n++] = (ciel_popup_item_t){"Remove item       Del", "delete", ACT_REMOVE};
        if (!actions[0].disabled)
            items[n++] = (ciel_popup_item_t){"Add files...      Ctrl+A", "new_folder", ACT_ADD_FILES};
        if (!actions[1].disabled)
            items[n++] = (ciel_popup_item_t){"Add folder...", "folder", ACT_ADD_FOLDER};
        if (app.entry_count)
            items[n++] = (ciel_popup_item_t){"Save archive...   Ctrl+S", "save", ACT_SAVE};
    } else {
        if (row && !row->parent_link)
            items[n++] = (ciel_popup_item_t){"Extract selected...", "save", ACT_EXTRACT_SEL};
        if (app.entry_count)
            items[n++] = (ciel_popup_item_t){"Extract all...    Ctrl+E", "folder_open", ACT_EXTRACT_ALL};
        items[n++] = (ciel_popup_item_t){"Open archive...   Ctrl+O", "folder", ACT_OPEN};
        items[n++] = (ciel_popup_item_t){"New archive       Ctrl+N", "new", ACT_NEW};
    }
    ciel_widget_popup(&ui, x, y, items, n);
}

static void handle_mouse(const ciel_gui_event_t *ev)
{
    int w = (int)ui.width, h = (int)ui.height;
    int wheel = (int32_t)ev->ch;
    if (wheel && app.row_count) {
        int next = (int)app.scroll - wheel * 3;
        int max_s = (int)app.row_count - visible_rows();
        if (max_s < 0) max_s = 0;
        if (next < 0) next = 0;
        if (next > max_s) next = max_s;
        if ((unsigned)next != app.scroll) {
            app.scroll = (unsigned)next;
            ui.dirty = true;
        }
        return;
    }

    if (app.drag_scroll) {
        if (ev->mods & CIEL_GUI_MOUSE_LEFT) {
            int pos = ciel_scrollbar_position(arch_scrollbar(&app, w, h), ev->y);
            if (pos >= 0 && (unsigned)pos != app.scroll) {
                app.scroll = (unsigned)pos;
                ui.dirty = true;
            }
        } else {
            app.drag_scroll = false;
        }
        return;
    }

    ciel_rows_t rows = {ARCH_LIST_Y, ARCH_ROW_H, (int)app.scroll, visible_rows(), (int)app.row_count};
    int hit = ciel_row_at(rows, ev->y);
    if (ev->code & CIEL_GUI_MOUSE_RIGHT) {
        if (ev->y >= ARCH_LIST_Y && ev->y < h - ARCH_STATUS_H && ev->x < w - ARCH_TRACK)
            context_menu(ev->x, ev->y, hit);
        return;
    }

    if (!(ev->code & CIEL_GUI_MOUSE_LEFT))
        return;

    /* Scrollbar */
    if (ev->x >= w - ARCH_TRACK && ev->y >= ARCH_LIST_Y - ARCH_HEADER && ev->y < h - ARCH_STATUS_H) {
        int pos = ciel_scrollbar_position(arch_scrollbar(&app, w, h), ev->y);
        if (pos >= 0) {
            app.scroll = (unsigned)pos;
            app.drag_scroll = true;
            ui.dirty = true;
        }
        return;
    }

    /* Column header sort */
    if (ev->y >= ARCH_LIST_Y - ARCH_HEADER && ev->y < ARCH_LIST_Y) {
        int col[COL_END + 1];
        for (int i = 0; i <= COL_END; i++)
            col[i] = arch_column_x(&app, w, i);
        for (int i = 0; i < COL_END; i++) {
            if (ev->x >= col[i] && ev->x < col[i + 1]) {
                toggle_sort(i);
                ui.dirty = true;
                return;
            }
        }
        return;
    }

    /* File rows */
    if (ev->y >= ARCH_LIST_Y && ev->y < h - ARCH_STATUS_H && app.row_count) {
        if (hit >= 0 && (unsigned)hit < app.row_count) {
            uint32_t t = now_ms();
            bool dbl = (unsigned)hit == last_click && t - last_click_ms < 450;
            app.selected = (unsigned)hit;
            last_click = (unsigned)hit;
            last_click_ms = t;
            if (dbl) {
                last_click = ARCH_MAX_ENTRIES + 1;
                activate_row(app.selected);
            } else if (!app.creating && !app.rows[hit].parent_link)
                export_ticket = ciel_gui_drag_export(ui.handle);
            ensure_visible();
            ui.dirty = true;
        }
    }
}

int main(int argc, char **argv)
{
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Archiver", roomy ? 680 : 460, roomy ? 440 : 320) < 0)
        return 1;
    ui.on_paint = paint;
    ui.on_action = handle_action;
    ciel_gui_drop_target(ui.handle, CIEL_DROP_FILES);

    if (argc > 1 && *argv[1]) {
        if (argv[1][0] == '/')
            perform(PICK_OPEN, argv[1], false);
        else {
            char resolved[CIEL_PATH_MAX];
            if (ciel_path(CIEL_PATH_CWD, argv[1], resolved, sizeof(resolved)) == 0)
                perform(PICK_OPEN, resolved, false);
            else
                perform(PICK_OPEN, argv[1], false);
        }
    }

    ciel_gui_event_t ev;
    while (!closing) {
        update_menus();
        if (ciel_widget_pump(&ui, &ev) != 1 || ev.type == CIEL_GUI_CLOSE)
            break;
        if (ev.type == CIEL_GUI_DROP || ev.type == CIEL_GUI_DRAG_SAVE) {
            receive_drop(&ev);
            continue;
        }
        if (picker.pid) {
            int choice = ciel_portal_poll(&picker);
            if (ev.type == CIEL_GUI_RESIZE || choice != CIEL_DIALOG_WAIT)
                ui.dirty = true;
            if (choice != CIEL_DIALOG_WAIT)
                finish_portal(choice);
            continue;
        }
        if (prompt.kind) {
            password_event(&ev);
            continue;
        }
        if (ciel_widget_event(&ui, &ev))
            continue;
        if (ev.type == CIEL_GUI_KEY) {
            handle_key(&ev);
        } else if (ev.type == CIEL_GUI_MOUSE) {
            handle_mouse(&ev);
        } else if (ev.type == CIEL_GUI_RESIZE) {
            ensure_visible();
            ui.dirty = true;
        }
    }

    ciel_portal_cancel(&picker);
    ciel_secret_clear(&prompt, sizeof(prompt));
    arch_clear(&app);
    free(app.entries);
    free(app.rows);
    ciel_widget_close(&ui);
    return 0;
}
