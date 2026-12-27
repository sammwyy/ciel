#include "diskman.h"
#include "view.h"

enum { OPEN = 100, PARENT, PROPERTIES, CLOSE, RESCAN, MAP };
static ciel_widget_view_t ui;
static disk_t rows[DISK_PAGE];
static disk_view_t view = {.show_map = true};
static int first, selected, count;
static unsigned gap_length;
static bool more, admin, persistent, closing;
static unsigned checked, total;
static const char *message;
static unsigned form, field;
static char name[32], size[11];
static ciel_input_edit_t edit[2];

static ciel_disk_info_t *current(void)
{
    return count ? &rows[selected].info : NULL;
}

static void refresh(void)
{
    gap_length = 0;
    count = 0;
    more = false;
    while (count <= DISK_PAGE) {
        disk_t item;
        int r = disk_list(first + count, &item, admin);
        if (r < 1) {
            if (r < 0)
                message = ciel_strerror(r);
            break;
        }
        if (count == DISK_PAGE) {
            more = true;
            break;
        }
        rows[count++] = item;
    }
    if (!count && first) {
        first = 0;
        refresh();
        return;
    }
    if (selected >= count)
        selected = count ? count - 1 : 0;
    ui.dirty = true;
}

static void move(int delta)
{
    rows[selected].gap_start = gap_length = 0;
    if (selected + delta >= 0 && selected + delta < count)
        selected += delta;
    else if ((delta > 0 && more) || (delta < 0 && first)) {
        first += delta;
        refresh();
    }
    message = NULL;
}

const char *disk_state(const disk_t *disk)
{
    const ciel_disk_info_t *d = &disk->info;
    if (d->flags & CIEL_DISK_PROTECTED) return "System / reserved";
    if (d->flags & CIEL_DISK_RECOVERY) return "Needs repair";
    if (d->flags & CIEL_DISK_WRITABLE) return "Read / write";
    if (*d->mount) return "Read-only";
    if (disk->blank) return "No table";
    if (!d->start && disk->managed) return "Ciel MBR";
    if (d->flags & CIEL_DISK_PARTITIONED) return "Partitioned";
    return "Not mounted";
}

static ciel_menu_item_t disk_menu[] = {
    {.label = "Select parent disk", .action = PARENT},
    {.label = "New volume...", .action = CREATE},
    {.label = "Properties...", .action = PROPERTIES},
    {.label = "Close", .action = CLOSE}
};
static ciel_menu_item_t volume_menu[] = {
    {.label = "Open in Files", .action = OPEN},
    {.label = "Mount", .action = CIEL_DISK_MOUNT},
    {.label = "Unmount", .action = CIEL_DISK_UNMOUNT},
    {.label = "Enable writes", .action = CIEL_DISK_WRITE},
    {.label = "Make read-only", .action = CIEL_DISK_READONLY},
    {.label = "Remember mount...", .action = CIEL_DISK_REMEMBER},
    {.label = "Forget mount", .action = CIEL_DISK_FORGET},
    {.label = "Delete volume...", .action = DELETE_VOLUME}
};
static ciel_menu_item_t view_menu[] = {
    {.label = "Disk map", .action = MAP, .checked = true},
    {.label = "Refresh       F5", .action = RESCAN}
};
static const ciel_menu_t menus[] = {
    CIEL_MENU("Disk", disk_menu), CIEL_MENU("Volume", volume_menu), CIEL_MENU("View", view_menu)
};

static unsigned actions[4], available;

static void collect_actions(void)
{
    ciel_disk_info_t *d = current();
    available = 0;
    if (!d || (d->flags & CIEL_DISK_PROTECTED))
        return;
    if (*d->mount)
        actions[available++] = OPEN;
    if (!admin)
        return;
    if (*d->mount) {
        actions[available++] = CIEL_DISK_UNMOUNT;
        if (d->flags & CIEL_DISK_CAN_WRITE)
            actions[available++] = d->flags & CIEL_DISK_WRITABLE ? CIEL_DISK_READONLY : CIEL_DISK_WRITE;
        if (*d->identity)
            actions[available++] = d->flags & CIEL_DISK_SAVED ? CIEL_DISK_FORGET : CIEL_DISK_REMEMBER;
    } else if (rows[selected].free_mib && (!gap_length || gap_length >= 4))
        actions[available++] = CREATE;
    else if (!gap_length && !(d->flags & CIEL_DISK_PARTITIONED) &&
             (!rows[selected].managed || d->start)) {
        actions[available++] = CIEL_DISK_MOUNT;
        if (d->start && rows[selected].managed && (d->flags & CIEL_DISK_IDLE))
            actions[available++] = DELETE_VOLUME;
    }
}

static void options(void)
{
    collect_actions();
    disk_menu[0].disabled = !selected || !rows[selected].info.start;
    disk_menu[1].disabled = !available || actions[0] != CREATE;
    disk_menu[2].disabled = !count;
    for (unsigned i = 0; i < menus[1].count; i++) {
        volume_menu[i].disabled = true;
        for (unsigned j = 0; j < available; j++)
            if (actions[j] == volume_menu[i].action)
                volume_menu[i].disabled = false;
    }
}

static void context_menu(int x, int y)
{
    static ciel_popup_item_t items[6];
    static const char *const icons[] = {
        "folder_open", "drive", "drive", "editor", "lock", "save", "undo", "delete"
    };
    unsigned n = 0;
    if (!disk_menu[1].disabled)
        items[n++] = (ciel_popup_item_t){disk_menu[1].label, "new", CREATE};
    for (unsigned i = 0; i < menus[1].count; i++)
        if (!volume_menu[i].disabled)
            items[n++] = (ciel_popup_item_t){volume_menu[i].label, icons[i], volume_menu[i].action};
    items[n++] = (ciel_popup_item_t){disk_menu[2].label, "info", PROPERTIES};
    ciel_widget_popup(&ui, x, y, items, n);
}

static ciel_box_t input(unsigned index)
{
    return (ciel_box_t){(int)ui.width / 2 - 66, (int)ui.height / 2 - 54 + (int)index * 36, 226, 28};
}

static void paint_form(ciel_canvas_t *c, int x, int y)
{
    const ciel_gui_theme_t *t = c->theme;
    bool create = form == CREATE;
    ciel_canvas_fill(c, x, y, 364, 214, t->panel);
    ciel_canvas_frame(c, x, y, 364, 214, t->accent);
    ciel_canvas_gradient(c, x + 1, y + 1, 362, 31, t->accent, t->selection);
    ciel_canvas_text(c, x + 12, y + 8, 334, create ? "New FAT16 volume" : "Remember mount name", t->accent_text);
    ciel_canvas_text(c, x + 16, y + 59, 94, create ? "Label" : "/volumes/", t->foreground);
    ciel_canvas_input(c, input(0), name, &edit[0], !field);
    if (create) {
        ciel_canvas_text(c, x + 16, y + 95, 94, "Size (MiB)", t->foreground);
        ciel_canvas_input(c, input(1), size, &edit[1], field);
    } else {
        ciel_canvas_text(c, x + 16, y + 94, 332, "All users. Read-only at startup.", t->foreground);
        ciel_canvas_text(c, x + 16, y + 115, 332, persistent ? "Saved on the system disk." :
                         "Live: kept in RAM until shutdown.", t->muted);
    }
    ciel_canvas_text(c, x + 16, y + 140, 332, message ? message : create ?
                     "A-Z, 0-9, _  |  Tab to edit size" : "Use letters, digits, - or _",
                     message ? t->danger : t->muted);
    ciel_canvas_button(c, x + 132, y + 171, 98, 29, "Cancel", false);
    ciel_canvas_button(c, x + 240, y + 171, 108, 29, create ? "Create" : "Save", true);
}

static ciel_dialog_t deletion(void)
{
    return (ciel_dialog_t){{(int)ui.width / 2 - 188, (int)ui.height / 2 - 76, 376, 152},
                           "Delete partition?", "Delete", "Cancel"};
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    int w = v->width, h = v->height;
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_fill(c, 0, 0, w, h, t->panel);
    if (w < MIN_WIDTH || h < MIN_HEIGHT) {
        ciel_canvas_text(c, 12, 40, w - 24, "Enlarge the window to manage disks.", t->foreground);
        return;
    }
    if (!c->tx && !c->ty)
        disk_layout(&view, w, h, rows, count, selected, more);
    ciel_disk_info_t *d = current();
    const char *hint = message;
    if (!hint && count && rows[selected].blank)
        hint = "Right-click > New volume...  Checks disk first.";
    if (!hint && admin && gap_length && !available)
        hint = gap_length < 4 ? "A new volume requires at least 4 MiB" :
               !(d->flags & CIEL_DISK_IDLE) ? "Unmount all partitions on this disk to edit it" :
               "The four primary partition slots are in use";
    disk_paint(&view, c, rows, count, selected, admin, hint);
    if (total) {
        int x = w / 2 - 170, y = h / 2 - 52;
        ciel_canvas_fill(c, x, y, 340, 104, t->panel);
        ciel_canvas_frame(c, x, y, 340, 104, t->accent);
        ciel_canvas_text(c, x + 15, y + 13, 310, "Checking for existing data...", t->foreground);
        ciel_canvas_progress(c, x + 15, y + 40, 310, 18, checked, total);
        ciel_canvas_text(c, x + 15, y + 72, 310, "Esc to cancel before writing", t->muted);
    } else if (form == PROPERTIES)
        disk_properties(c, rows + selected, gap_length);
    else if (form == DELETE_VOLUME) {
        ciel_dialog_t dialog = deletion();
        ciel_canvas_dialog(c, dialog);
        int x = dialog.box.x + 14, y = dialog.box.y + 36;
        ciel_canvas_text(c, x, y, 340, d->name, t->foreground);
        ciel_canvas_text(c, x, y + 21, 340, "Files on this partition will be lost.", t->danger);
        ciel_canvas_text(c, x, y + 42, 340, "Ctrl+Enter to delete. Esc to cancel.", t->muted);
    } else if (form)
        paint_form(c, w / 2 - 182, h / 2 - 107);
}

static bool check_progress(unsigned done, unsigned mib)
{
    ciel_wait_item_t window = {CIEL_WAIT_WINDOW, ui.handle, CIEL_EVENT, 0};
    while (ciel_wait_many(&window, 1, 0) > 0) {
        ciel_gui_event_t e;
        if (ciel_widget_read(&ui, &e) != 1 || e.type == CIEL_GUI_CLOSE) {
            closing = true;
            return false;
        }
        if (e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_ESCAPE)
            return false;
    }
    total = mib;
    checked = done;
    ciel_widget_invalidate(&ui, (int)ui.width / 2 - 170, (int)ui.height / 2 - 52, 340, 104);
    return !ciel_widget_flush(&ui);
}

static unsigned max_volume(void)
{
    unsigned n = gap_length ?: rows[selected].free_mib;
    return n < MAX_FAT16_MIB ? n : MAX_FAT16_MIB;
}

static void request(unsigned action)
{
    unsigned mib = 0;
    if (form && form != DELETE_VOLUME) {
        if (!*name) {
            message = "Enter a name.";
            return;
        }
        for (unsigned i = 0; name[i]; i++) {
            char ch = name[i];
            if (form == CREATE && ch >= 'a' && ch <= 'z')
                ch -= 'a' - 'A';
            if (!(ch >= 'A' && ch <= 'Z') && !(ch >= '0' && ch <= '9') && ch != '_' &&
                !(form == CIEL_DISK_REMEMBER && (ch == '-' || (ch >= 'a' && ch <= 'z')))) {
                message = "Invalid character in name.";
                return;
            }
            name[i] = ch;
        }
        if (form == CREATE) {
            for (unsigned i = 0; size[i]; i++) {
                if (size[i] < '0' || size[i] > '9') {
                    message = "Use a whole number of MiB.";
                    return;
                }
                mib = mib * 10 + size[i] - '0';
            }
            if (mib < 4 || mib > max_volume()) {
                message = "Use 4 MiB up to the available space.";
                return;
            }
        }
    }
    form = 0;
    if (action == CREATE) {
        message = "Checking disk and creating FAT16 volume...";
        ui.dirty = true;
        ciel_widget_flush(&ui);
    }
    int r = disk_operate(&rows[selected], action, name, mib, check_progress);
    total = 0;
    message = !r ? (action == CREATE ? "Created. Right-click the partition > Mount." :
                    "Operation completed.") :
              r == DISK_CANCELLED ? "Cancelled. No changes made." :
              r == CIEL_ERR_NOT_EMPTY ? "Disk contains data. No changes made." :
              r == CIEL_ERR_FORMAT ? "No supported filesystem found to mount." : ciel_strerror(r);
    refresh();
}

static void focus(unsigned index)
{
    field = index;
    ciel_input_begin(&edit[field], field ? size : name, true);
}

static void activate(unsigned action)
{
    message = NULL;
    if (action == OPEN) {
        char path[CIEL_PATH_MAX];
        if (ciel_path(CIEL_PATH_VOLUMES, current()->mount, path, sizeof(path)) ||
            ciel_launch_default("file_manager", path) < 0)
            message = "Cannot open the volume.";
    } else if (action == DELETE_VOLUME)
        form = action;
    else if (action == CREATE || action == CIEL_DISK_REMEMBER) {
        form = action;
        ciel_strlcpy(name, form == CREATE ? "DATA" : current()->mount, sizeof(name));
        ciel_u32(size, max_volume());
        focus(0);
    } else
        request(action);
}

static void on_action(ciel_widget_view_t *v, unsigned id, void *context)
{
    (void)v;
    (void)context;
    if (id == CLOSE)
        closing = true;
    else if (id == MAP) {
        if (gap_length)
            rows[selected].gap_start = gap_length = 0;
        view_menu[0].checked = view.show_map = !view.show_map;
    } else if (id == RESCAN) {
        message = NULL;
        refresh();
    } else if (id == PARENT) {
        while (selected && rows[selected].info.start)
            move(-1);
    } else if (id == PROPERTIES)
        form = PROPERTIES;
    else
        activate(id);
}

static bool handle(ciel_gui_event_t e)
{
    if (e.type == CIEL_GUI_CLOSE)
        return false;
    if (!form && count && !ui.popup.count && ui.menu.open < 0 &&
        e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_F10 && (e.mods & CIEL_MOD_SHIFT)) {
        context_menu(60, 56 + (selected - view.first) * 22);
        return true;
    }
    if (!form && ciel_widget_event(&ui, &e))
        return !closing;
    bool key = e.type == CIEL_GUI_KEY;
    bool click = e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT;
    int w = ui.width, h = ui.height;
    if (key && e.code == CIEL_KEY_ESCAPE) {
        if (!form)
            return false;
        form = 0;
        message = NULL;
    } else if (form == PROPERTIES) {
        if (ciel_dialog_event(properties_dialog(w, h), &e) == CIEL_DIALOG_CANCEL)
            form = 0;
    } else if (w < MIN_WIDTH || h < MIN_HEIGHT)
        return true;
    else if (form == DELETE_VOLUME) {
        int response = ciel_dialog_event(deletion(), &e);
        if (response == CIEL_DIALOG_ACCEPT || (key && e.code == CIEL_KEY_ENTER && (e.mods & CIEL_MOD_CTRL)))
            request(form);
        else if (response == CIEL_DIALOG_CANCEL)
            form = 0;
    } else if (form) {
        int x = e.x - w / 2 + 182, y = e.y - h / 2 + 107;
        if ((key && e.code == CIEL_KEY_ENTER) || (click && x >= 240 && x < 348 && y >= 171 && y < 200))
            request(form);
        else if (click && x >= 132 && x < 230 && y >= 171 && y < 200) {
            form = 0;
            message = NULL;
        } else if (form == CREATE && key && e.code == CIEL_KEY_TAB)
            focus(!field);
        else {
            if (click && x >= 116 && x < 342 && y >= 53 && y < (form == CREATE ? 117 : 81))
                focus(y >= 89);
            if (ciel_input_event(&edit[field], input(field), field ? size : name,
                                 field ? 5 : form == CREATE ? 12 : sizeof(name), &e))
                message = NULL;
        }
    } else if (key && e.code == CIEL_KEY_F5) {
        message = NULL;
        refresh();
    } else if (e.type == CIEL_GUI_MOUSE && e.y >= CIEL_MENU_HEIGHT &&
               (click || (e.code & CIEL_GUI_MOUSE_RIGHT))) {
        unsigned gap = 0, length = 0;
        int hit = disk_hit(&view, e.x, e.y, &gap, &length);
        if (hit >= 0 && hit < count) {
            rows[selected].gap_start = 0;
            selected = hit;
            rows[selected].gap_start = gap;
            gap_length = length;
            message = NULL;
            options();
            if (e.code & CIEL_GUI_MOUSE_RIGHT)
                context_menu(e.x, e.y);
        }
    } else if (e.type == CIEL_GUI_MOUSE && e.ch)
        move((int)e.ch > 0 ? -1 : 1);
    else if (key && (e.code == CIEL_KEY_UP || e.code == CIEL_KEY_DOWN))
        move(e.code == CIEL_KEY_UP ? -1 : 1);
    else if (key) {
        for (unsigned i = 0; i < available; i++) {
            if (e.ch == '1' + i || (!i && e.code == CIEL_KEY_ENTER)) {
                activate(actions[i]);
                break;
            }
        }
    }
    return true;
}

int main(int argc, char **argv)
{
    if (argc > 1)
        return disk_cli(argc, argv);
    persistent = ciel_ioctl(0, CIEL_IOCTL_PROFILE_PERSISTENT, 0) == 1;
    if (ciel_widget_open(&ui, "Disk Manager", ciel_widget_roomy() ? 708 : 618,
                         ciel_widget_roomy() ? 492 : 408) < 0)
        return disk_cli(argc, argv);
    ui.on_paint = paint;
    ui.on_action = on_action;
    if (ciel_widget_menus(&ui, menus, sizeof(menus) / sizeof(*menus)) < 0)
        return 1;
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    refresh();
    ui.dirty = true;
    ciel_widget_flush(&ui);
    admin = !disk_authorize();
    refresh();
    options();
    ciel_gui_event_t e;
    while (ciel_widget_pump(&ui, &e) == 1 && handle(e) && !closing) {
        if (e.type == CIEL_GUI_HOVER)
            continue;
        options();
        ui.dirty = true;
    }
    ciel_widget_close(&ui);
    return 0;
}
