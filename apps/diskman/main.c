#include "diskman.h"
#include "view.h"

enum { OPEN = 100, PARENT, PROPERTIES, CLOSE, RESCAN, MAP, MEDIA };
static ciel_widget_view_t ui;
static disk_t rows[DISK_PAGE];
static disk_view_t view = {.show_map = true};
static int first, selected, count;
static unsigned gap_length;
static bool more, admin, persistent, closing, formatting;
static unsigned checked, total;
static const char *message;
static unsigned form, field;
static format_t format;
static bool confirm_quick;
static char name[32], size[11];
static ciel_input_edit_t edit[2];
enum { FORM_W = 574, FORM_H = 328, INPUT_W = FORM_W - 144, INPUT_X = 124 - FORM_W / 2 };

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
    if (d->flags & CIEL_DISK_LOCKED) return "In use";
    if (d->flags & CIEL_DISK_INSTALLED) return "Offline Ciel";
    if (d->flags & CIEL_DISK_PROTECTED) return "System / reserved";
    if (d->flags & CIEL_DISK_RECOVERY) return "Needs repair";
    if (d->flags & CIEL_DISK_WRITABLE) return "Read / write";
    if (*d->mount) return "Read-only";
    if (disk->blank) return "No table";
    if (!d->start && disk->managed) return disk->gpt ? "Ciel GPT" : "Ciel MBR";
    if (d->flags & CIEL_DISK_PARTITIONED) return "Partitioned";
    return "Not mounted";
}

static ciel_menu_item_t disk_menu[] = {
    {.label = "Select parent disk", .action = PARENT},
    {.label = "New volume...", .action = CREATE},
    {.label = "Properties...", .action = PROPERTIES},
    {.label = "Remove Ciel...", .action = CIEL_DISK_REMOVE_INSTALL},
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
static ciel_menu_item_t media_menu[] = {
    {.label = "Ask on connection", .action = MEDIA + CIEL_MEDIA_ASK},
    {.label = "Mount read-only", .action = MEDIA + CIEL_MEDIA_READONLY},
    {.label = "Leave unmounted", .action = MEDIA + CIEL_MEDIA_IGNORE}
};
static int media_policy, generation;
static const ciel_menu_t menus[] = {
    CIEL_MENU("Disk", disk_menu), CIEL_MENU("Volume", volume_menu), CIEL_MENU("View", view_menu),
    CIEL_MENU("Media", media_menu)
};

static unsigned actions[4], available;

static void collect_actions(void)
{
    ciel_disk_info_t *d = current();
    available = 0;
    if (!d || (d->flags & CIEL_DISK_LOCKED))
        return;
    if (d->flags & CIEL_DISK_PROTECTED) {
        if (admin && (d->flags & CIEL_DISK_INSTALLED) && (d->flags & CIEL_DISK_INSTALLABLE))
            actions[available++] = CIEL_DISK_REMOVE_INSTALL;
        return;
    }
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
    for (int i = 0; i <= CIEL_MEDIA_IGNORE; i++) {
        media_menu[i].checked = media_policy == i;
        media_menu[i].disabled = !admin;
    }
    disk_menu[0].disabled = !selected || !rows[selected].info.start;
    disk_menu[1].disabled = !available || actions[0] != CREATE;
    disk_menu[2].disabled = !count;
    disk_menu[3].disabled = !available || actions[0] != CIEL_DISK_REMOVE_INSTALL;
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
    if (!disk_menu[3].disabled)
        items[n++] = (ciel_popup_item_t){disk_menu[3].label, "delete", CIEL_DISK_REMOVE_INSTALL};
    for (unsigned i = 0; i < menus[1].count; i++)
        if (!volume_menu[i].disabled)
            items[n++] = (ciel_popup_item_t){volume_menu[i].label, icons[i], volume_menu[i].action};
    items[n++] = (ciel_popup_item_t){disk_menu[2].label, "info", PROPERTIES};
    ciel_widget_popup(&ui, x, y, items, n);
}

static ciel_box_t input(unsigned index)
{
    if (form == CREATE)
        return (ciel_box_t){(int)ui.width / 2 + INPUT_X, (int)ui.height / 2 - 100 + (int)index * 34, INPUT_W, 27};
    return (ciel_box_t){(int)ui.width / 2 - 66, (int)ui.height / 2 - 54, 226, 28};
}

static ciel_radios_t choice(unsigned index)
{
    if (index == 3)
        return (ciel_radios_t){{(int)ui.width / 2 + INPUT_X, (int)ui.height / 2 - 131, 140, 26}, 2, 6};
    return (ciel_radios_t){{(int)ui.width / 2 + INPUT_X, (int)ui.height / 2 - 32 +
                             (int)index * 32, INPUT_W, 26}, index ? 2 : FORMAT_COUNT, 6};
}

static ciel_dialog_t warning(void)
{
    return (ciel_dialog_t){{(int)ui.width / 2 - 202, (int)ui.height / 2 - 78, 404, 156},
                           "Quick format?", "Format", "Cancel"};
}

static unsigned usable_mib(void)
{
    if (format.gpt && rows[selected].blank)
        return (current()->disk_sectors - 33) / 2048 - 1;
    return gap_length ?: rows[selected].free_mib;
}

static bool choose_table(void)
{
    return rows[selected].blank && current()->disk_sectors <= UINT32_MAX;
}

static void paint_form(ciel_canvas_t *c, int x, int y)
{
    const ciel_gui_theme_t *t = c->theme;
    bool create = form == CREATE;
    bool remove = form == CIEL_DISK_REMOVE_INSTALL;
    int height = create ? FORM_H : 214, width = create ? FORM_W : 364;
    ciel_canvas_fill(c, x, y, width, height, t->panel);
    ciel_canvas_frame(c, x, y, width, height, t->accent);
    ciel_canvas_gradient(c, x + 1, y + 1, width - 2, 31, t->accent, t->selection);
    ciel_canvas_text(c, x + 12, y + 8, 334, create ? "New volume" :
                     remove ? "Remove Ciel from disk?" : "Remember mount name", t->accent_text);
    ciel_canvas_text(c, x + 16, y + (create ? 69 : 59), 94, create ? "Label" :
                     remove ? current()->name : "/volumes/", t->foreground);
    ciel_canvas_input(c, input(0), name, &edit[0], !field);
    if (create) {
        char capacity[28], mount[48] = "Mount at /volumes/";
        ciel_u32(capacity, usable_mib());
        ciel_strlcpy(capacity + strlen(capacity), " MiB free", 10);
        ciel_canvas_text(c, x + 16, y + 39, 100, current()->name, t->accent);
        if (choose_table()) {
            static const char *const tables[] = {"MBR", "GPT"};
            ciel_canvas_radios(c, choice(3), tables, format.gpt);
        } else
            ciel_canvas_text(c, x + 124, y + 39, 126, format.gpt ? "GPT" : "MBR / Primary", t->muted);
        ciel_canvas_text(c, x + 272, y + 39, 158, capacity, t->muted);
        ciel_canvas_text(c, x + 16, y + 103, 94, "Size (MiB)", t->foreground);
        ciel_canvas_input(c, input(1), size, &edit[1], field == 1);
        static const char *const names[] = {"FAT16", "FAT32", "EXT2", "EXT4", "exFAT", "NTFS"};
        static const char *const modes[] = {"Full", "Quick"};
        ciel_canvas_text(c, x + 16, y + 137, 94, "Filesystem", t->foreground);
        ciel_canvas_text(c, x + 16, y + 169, 94, "Format", t->foreground);
        ciel_canvas_radios(c, choice(0), names, format.type);
        ciel_canvas_radios(c, choice(1), modes, format.quick);
        if (field == 2 || field == 3 || field == 5) {
            ciel_box_t b = choice(field - 2).box;
            ciel_canvas_frame(c, b.x - 2, b.y, b.width + 4, b.height, t->accent);
        }
        size_t offset = strlen(mount);
        ciel_strlcpy(mount + offset, name, sizeof(mount) - offset);
        for (char *p = mount + offset; *p; p++)
            if (*p >= 'a' && *p <= 'z')
                *p -= 'a' - 'A';
        ciel_canvas_checkbox(c, x + 16, y + 200, 305, mount, !format.skip_mount, field == 4);
        ciel_canvas_text(c, x + 332, y + 200, 96, "Read-only", t->muted);
        ciel_canvas_text(c, x + 16, y + 231, 410, format.quick ?
                         "Metadata only. Skips full disk check." :
                         rows[selected].blank ? "Checks the entire disk before writing." :
                         "Checks the entire selected region.", t->muted);
    } else if (remove) {
        ciel_canvas_text(c, x + 16, y + 94, 332, "Erases all partitions, accounts and files.", t->danger);
        ciel_canvas_text(c, x + 16, y + 115, 332, "Use Updater to keep your files.", t->foreground);
    } else {
        ciel_canvas_text(c, x + 16, y + 94, 332, "All users. Read-only at startup.", t->foreground);
        ciel_canvas_text(c, x + 16, y + 115, 332, persistent ? "Saved on the system disk." :
                         "Live: kept in RAM until shutdown.", t->muted);
    }
    static const char *const hints[] = {"FAT16: 4 to 2047 MiB", "FAT32: 33 MiB minimum",
                                        "EXT2: 4 MiB to just under 16 TiB, supports symlinks",
                                        "EXT4: 4 MiB journal on volumes of 16 MiB or more",
                                        "exFAT: removable media and files over 4 GiB",
                                        "NTFS: 64 MiB to 8 TiB, Ciel-managed volume"};
    ciel_canvas_text(c, x + 16, y + height - 74, width - 32, message ? message : create ?
                     hints[format.type] : remove ? "Type the device name to confirm." : "Use letters, digits, - or _",
                     message ? t->danger : t->muted);
    ciel_canvas_button(c, x + width - 232, y + height - 43, 98, 29, "Cancel", false);
    if (!remove || !strcmp(name, current()->name))
        ciel_canvas_button(c, x + width - 124, y + height - 43, 108, 29,
                           create ? "Create" : remove ? "Erase disk" : "Save", true);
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
    if (d && (d->flags & CIEL_DISK_LOCKED))
        hint = "Another disk operation is in progress. Wait for it to finish.";
    if (!hint && d && (d->flags & CIEL_DISK_INSTALLED))
        hint = "Use Installer to reinstall or Updater to keep your files.";
    if (!hint && count && rows[selected].blank)
        hint = "Right-click > New volume... Choose format and size.";
    if (!hint && admin && gap_length && !available)
        hint = gap_length < 4 ? "A new volume requires at least 4 MiB" :
               !(d->flags & CIEL_DISK_IDLE) ? "Unmount all partitions on this disk to edit it" :
               "The four primary partition slots are in use";
    disk_paint(&view, c, rows, count, selected, admin, hint);
    if (total) {
        int x = w / 2 - 170, y = h / 2 - 52;
        ciel_canvas_fill(c, x, y, 340, 104, t->panel);
        ciel_canvas_frame(c, x, y, 340, 104, t->accent);
        ciel_canvas_text(c, x + 15, y + 13, 310, formatting ? "Formatting volume..." :
                         "Checking disk before formatting...", t->foreground);
        ciel_canvas_progress(c, x + 15, y + 40, 310, 18, checked, total);
        ciel_canvas_text(c, x + 15, y + 72, 310, formatting ? "Do not disconnect the disk." :
                         "Esc to cancel before writing", t->muted);
    } else if (confirm_quick) {
        ciel_dialog_t dialog = warning();
        ciel_canvas_dialog(c, dialog);
        int x = dialog.box.x + 14, y = dialog.box.y + 35;
        ciel_canvas_text(c, x, y, 360, d->name, t->foreground);
        ciel_canvas_text(c, x, y + 22, 372, "Unchecked data may be lost.", t->danger);
        ciel_canvas_text(c, x, y + 44, 372, "Ctrl+Enter to format. Esc to go back.", t->muted);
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
        paint_form(c, w / 2 - (form == CREATE ? FORM_W / 2 : 182),
                   h / 2 - (form == CREATE ? FORM_H / 2 : 107));
}

static bool check_progress(unsigned done, unsigned count, bool writing)
{
    ciel_wait_item_t window = {CIEL_WAIT_WINDOW, ui.handle, CIEL_EVENT, 0};
    while (ciel_wait_many(&window, 1, 0) > 0) {
        ciel_gui_event_t e;
        if (ciel_widget_read(&ui, &e) != 1 || e.type == CIEL_GUI_CLOSE) {
            closing = true;
            return false;
        }
        if (!writing && e.type == CIEL_GUI_KEY && e.code == CIEL_KEY_ESCAPE)
            return false;
    }
    formatting = writing;
    total = count;
    checked = done;
    ciel_widget_invalidate(&ui, (int)ui.width / 2 - 170, (int)ui.height / 2 - 52, 340, 104);
    return !ciel_widget_flush(&ui);
}

static unsigned max_volume(void)
{
    unsigned n = usable_mib();
    unsigned limit = is_ext(format.type) ? MAX_EXT2_MIB :
                     format.type == FORMAT_EXFAT ? (1u << 27) - 1 :
                     format.type == FORMAT_NTFS ? MAX_NTFS_MIB :
                     format.type == FORMAT_FAT16 ? MAX_FAT16_MIB : UINT32_MAX / 2048 - 1;
    return n < limit ? n : limit;
}

static void request(unsigned action)
{
    unsigned mib = 0;
    if (form == CIEL_DISK_REMOVE_INSTALL) {
        if (strcmp(name, current()->name)) {
            message = "Device name does not match.";
            return;
        }
    } else if (form && form != DELETE_VOLUME) {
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
            if (!size[0] || mib > max_volume()) {
                mib = max_volume();
                ciel_u32(size, mib);
                message = "Size adjusted to maximum. Review and confirm.";
                return;
            }
            if (mib < (format.type == FORMAT_FAT32 ? MIN_FAT32_MIB : format.type == FORMAT_NTFS ? 64 : 4)) {
                message = format.type == FORMAT_NTFS ? "Need 64 MiB to 8 TiB within free space." :
                          format.type == FORMAT_FAT32 ? "Need 33 MiB up to available space." :
                          is_ext(format.type) ? "Need 4-16777215 MiB within free space." :
                          format.type == FORMAT_EXFAT ? "Need at least 4 MiB." :
                          "Need 4-2047 MiB within free space.";
                return;
            }
            if (format.quick && !confirm_quick) {
                confirm_quick = true;
                return;
            }
        }
    }
    confirm_quick = false;
    form = 0;
    if (action == CREATE) {
        message = format.quick ? "Creating volume..." : "Checking disk and creating volume...";
        ui.dirty = true;
        ciel_widget_flush(&ui);
    }
    format.mib = mib;
    int r = disk_operate(&rows[selected], action, name, format, check_progress);
    total = 0;
    message = !r ? (action == CIEL_DISK_REMOVE_INSTALL ? "Ciel removed. Choose New volume and Quick format." :
                    action == CREATE ? (format.skip_mount ? "Volume created." : "Created and mounted read-only.") :
                    "Operation completed.") :
              r == MOUNT_FAILED ? "Volume created but not mounted. Try Mount." :
              r == DISK_CANCELLED ? "Cancelled. No changes made." :
              r == CIEL_ERR_BUSY ? "Disk in use. Close open files or wait for the other operation." :
              r == CIEL_ERR_NOT_EMPTY ? "Disk contains data. No changes made." :
              r == CIEL_ERR_FORMAT ? "No supported filesystem found to mount." : ciel_strerror(r);
    refresh();
}

static void focus(unsigned index)
{
    field = index;
    if (field < 2)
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
    else if (action == CIEL_DISK_REMOVE_INSTALL) {
        form = action;
        name[0] = 0;
        focus(0);
    }
    else if (action == CREATE || action == CIEL_DISK_REMEMBER) {
        form = action;
        bool large = current()->disk_sectors > UINT32_MAX;
        format = (format_t){.type = large ? FORMAT_EXT2 :
                                    (gap_length ?: rows[selected].free_mib) > MAX_FAT16_MIB ?
                                    FORMAT_FAT32 : FORMAT_FAT16, .gpt = rows[selected].gpt || large};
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
    else if (id >= MEDIA && id <= MEDIA + CIEL_MEDIA_IGNORE) {
        if (!ciel_ioctl(0, CIEL_IOCTL_MEDIA_SET, id - MEDIA)) {
            media_policy = id - MEDIA;
            message = "New media policy updated.";
        }
    }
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
    if (confirm_quick) {
        int response = ciel_dialog_event(warning(), &e);
        if (response == CIEL_DIALOG_ACCEPT || (key && e.code == CIEL_KEY_ENTER && (e.mods & CIEL_MOD_CTRL)))
            request(CREATE);
        else if (response == CIEL_DIALOG_CANCEL)
            confirm_quick = false;
    } else if (key && e.code == CIEL_KEY_ESCAPE) {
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
        int height = form == CREATE ? FORM_H : 214, width = form == CREATE ? FORM_W : 364;
        int x = e.x - w / 2 + width / 2, y = e.y - h / 2 + height / 2;
        bool button = click && y >= height - 43 && y < height - 14;
        if ((key && e.code == CIEL_KEY_ENTER) || (button && x >= width - 124 && x < width - 16))
            request(form);
        else if (button && x >= width - 232 && x < width - 134) {
            form = 0;
            message = NULL;
        } else if (form == CREATE && key && e.code == CIEL_KEY_TAB) {
            unsigned fields = choose_table() ? 6 : 5;
            focus((field + (e.mods & CIEL_MOD_SHIFT ? fields - 1 : 1)) % fields);
        } else {
            if (form == CREATE && choose_table() && click && ciel_radio_at(choice(3), e.x, e.y) >= 0)
                focus(5);
            if (click && x >= 116 && x < width - 16 && y >= 53 && y < (form == CREATE ? 125 : 81))
                focus(y >= 98);
            if (form == CREATE && ((key && field == 4 && e.ch == ' ') ||
                (click && x >= 16 && x < width - 16 && y >= 196 && y < 220))) {
                focus(4);
                format.skip_mount = !format.skip_mount;
                return true;
            }
            if (form == CREATE && click)
                for (unsigned i = 0; i < 2; i++)
                    if (ciel_radio_at(choice(i), e.x, e.y) >= 0)
                        focus(i + 2);
            if (field == 4)
                return true;
            if (field >= 2) {
                int value = field == 2 ? format.type : field == 5 ? format.gpt : format.quick;
                int choices = choice(field - 2).count;
                int pick = click ? ciel_radio_at(choice(field - 2), e.x, e.y) : -1;
                if (key && (e.code == CIEL_KEY_LEFT || e.code == CIEL_KEY_RIGHT || e.ch == ' '))
                    pick = (value + (e.code == CIEL_KEY_LEFT ? choices - 1 : 1)) % choices;
                if (pick >= 0 && value != pick) {
                    char previous[11];
                    ciel_u32(previous, max_volume());
                    if (field == 2)
                        format.type = pick;
                    else if (field == 5)
                        format.gpt = pick;
                    else
                        format.quick = pick;
                    if ((field == 2 || field == 5) && !strcmp(previous, size))
                        ciel_u32(size, max_volume());
                    message = NULL;
                }
            } else if (ciel_input_event(&edit[field], input(field), field ? size : name,
                                 field ? 9 : form == CREATE ? 12 : sizeof(name), &e))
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
    generation = ciel_ioctl(0, CIEL_IOCTL_DISK_GENERATION, 0);
    media_policy = ciel_ioctl(0, CIEL_IOCTL_MEDIA_GET, 0);
    ciel_gui_timer(ui.handle, 500);
    refresh();
    options();
    ciel_gui_event_t e;
    while (ciel_widget_pump(&ui, &e) == 1 && handle(e) && !closing) {
        if (e.type == CIEL_GUI_TIMER) {
            int current_generation = ciel_ioctl(0, CIEL_IOCTL_DISK_GENERATION, 0);
            if (generation == current_generation || form || ui.popup.count || ui.menu.open >= 0)
                continue;
            generation = current_generation;
            refresh();
        }
        if (e.type == CIEL_GUI_HOVER)
            continue;
        options();
        ui.dirty = true;
    }
    ciel_widget_close(&ui);
    return 0;
}
