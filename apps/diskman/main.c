#include "diskman.h"
#include <ciel/widgets.h>

enum { ROWS = 5, TOP = 78, ROW = 25, OPEN = 100 };
static ciel_widget_view_t ui;
static disk_t rows[ROWS];
static int first, selected, count;
static bool more, admin, persistent;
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
    count = 0;
    more = false;
    while (count <= ROWS) {
        disk_t item;
        int r = disk_list(first + count, &item, admin);
        if (r < 1) {
            if (r < 0)
                message = ciel_strerror(r);
            break;
        }
        if (count == ROWS) {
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
    if (disk->blank) return "Check empty";
    if (!d->start && disk->managed) return "Ciel MBR";
    if (d->flags & CIEL_DISK_PARTITIONED) return "Partition table";
    return "Not mounted";
}

static const char *const labels[] = {
    [CIEL_DISK_MOUNT] = "Mount", [CIEL_DISK_UNMOUNT] = "Unmount",
    [CIEL_DISK_WRITE] = "Enable write", [CIEL_DISK_READONLY] = "Read-only",
    [CIEL_DISK_REMEMBER] = "Remember...", [CIEL_DISK_FORGET] = "Forget",
    [CREATE] = "New volume...", [DELETE_VOLUME] = "Delete..."
};

static unsigned actions[4], buttons;

static void options(void)
{
    ciel_disk_info_t *d = current();
    buttons = 0;
    if (!d || (d->flags & CIEL_DISK_PROTECTED))
        return;
    if (*d->mount)
        actions[buttons++] = OPEN;
    if (!admin)
        return;
    if (*d->mount) {
        actions[buttons++] = CIEL_DISK_UNMOUNT;
        if (d->flags & CIEL_DISK_CAN_WRITE)
            actions[buttons++] = d->flags & CIEL_DISK_WRITABLE ? CIEL_DISK_READONLY : CIEL_DISK_WRITE;
        if (*d->identity)
            actions[buttons++] = d->flags & CIEL_DISK_SAVED ? CIEL_DISK_FORGET : CIEL_DISK_REMEMBER;
    } else if (rows[selected].free_mib)
        actions[buttons++] = CREATE;
    else if (!(d->flags & CIEL_DISK_PARTITIONED)) {
        actions[buttons++] = CIEL_DISK_MOUNT;
        if (d->start && rows[selected].managed)
            actions[buttons++] = DELETE_VOLUME;
    }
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
    if (w < 508 || h < 358) {
        ciel_canvas_text(c, 12, 16, w - 24, "Enlarge the window to manage disks.", t->foreground);
        return;
    }
    ciel_canvas_gradient(c, 0, 0, w, 48, t->surface, t->background);
    ciel_canvas_icon(c, "drive", 13, 8, 32);
    ciel_canvas_text(c, 56, 8, w - 178, "Devices and partitions", t->foreground);
    ciel_canvas_text(c, 56, 26, w - 178, admin ? "Disk access granted until exit" :
                     "View only  /  No disk permission", t->muted);
    ciel_canvas_button(c, w - 104, 9, 92, 29, "Refresh", false);
    ciel_canvas_fill(c, 12, 52, w - 24, TOP + ROW * ROWS - 52, t->surface);
    ciel_canvas_frame(c, 11, 51, w - 22, TOP + ROW * ROWS - 50, t->border);
    ciel_canvas_fill(c, 12, 52, w - 24, 25, t->background);
    int x[] = {20, 135, 223, w - 165};
    const char *titles[] = {"Device", "MiB", "Volume", "Access"};
    for (int j = 0; j < 4; j++)
        ciel_canvas_text(c, x[j], 57, 80, titles[j], t->muted);
    for (int i = 0; i < count; i++) {
        ciel_disk_info_t *d = &rows[i].info;
        int y = TOP + i * ROW;
        if (i == selected)
            ciel_canvas_selection(c, (ciel_box_t){12, y, w - 24, ROW});
        char mib[11];
        uint64_t capacity = (d->sectors * d->sector_size) >> 20;
        ciel_u32(mib, capacity > UINT32_MAX ? UINT32_MAX : (unsigned)capacity);
        uint32_t fg = i == selected ? t->accent_text : t->foreground;
        ciel_canvas_text(c, x[0] + (d->start ? 14 : 0), y + 5, 98, d->name, fg);
        ciel_canvas_text(c, x[1], y + 5, 82, mib, fg);
        ciel_canvas_text(c, x[2], y + 5, x[3] - x[2] - 8, *d->mount ? d->mount : "-", fg);
        ciel_canvas_text(c, x[3], y + 5, 148, disk_state(&rows[i]), fg);
    }
    ciel_disk_info_t *d = current();
    const char *hint = "F5 refresh  /  Up and Down to select";
    if (d) {
        ciel_canvas_icon(c, "disk", 18, 219, 48);
        ciel_canvas_text(c, 80, 218, 114, d->start ? "Partition" : "Device", t->muted);
        ciel_canvas_text(c, 188, 218, w - 208, d->name, t->foreground);
        if (*d->mount) {
            ciel_canvas_text(c, 80, 239, 100, d->filesystem, t->muted);
            ciel_canvas_text(c, 188, 239, w - 208, d->identity, t->foreground);
            ciel_canvas_text(c, 80, 260, w - 98, d->flags & CIEL_DISK_SAVED ?
                             "Remembered for all users  /  Read-only on boot" : "Detected automatically", t->muted);
        } else if (rows[selected].free_mib) {
            char available[11];
            ciel_u32(available, rows[selected].free_mib);
            ciel_canvas_text(c, 80, 240, 308, "Largest free span (MiB)", t->muted);
            ciel_canvas_text(c, 290, 240, 110, available, t->foreground);
            hint = rows[selected].blank ? "Creation first verifies the entire disk is empty." :
                   "New volumes use the largest free span.";
        } else
            ciel_canvas_text(c, 80, 241, w - 98, d->flags & CIEL_DISK_PROTECTED ?
                             "Reserved by the system. No changes allowed." :
                             d->flags & CIEL_DISK_PARTITIONED ? "Select a partition to manage its volume." :
                             "Mount to inspect a supported filesystem.", t->muted);
    }
    int cell = (w - 20) / 4;
    for (unsigned i = 0; i < buttons; i++)
        ciel_canvas_button(c, 12 + cell * i, h - 70, cell - 5, 30,
                           actions[i] == OPEN ? "Open in Files" : labels[actions[i]], false);
    ciel_canvas_fill(c, 0, h - 30, w, 30, t->background);
    ciel_canvas_text(c, 12, h - 23, w - 22, message ? message : hint, t->foreground);
    if (form == DELETE_VOLUME) {
        ciel_dialog_t dialog = deletion();
        ciel_canvas_dialog(c, dialog);
        int x = dialog.box.x + 14, y = dialog.box.y + 36;
        ciel_canvas_text(c, x, y, 340, d->name, t->foreground);
        ciel_canvas_text(c, x, y + 21, 340, "Files on this partition will be lost.", t->danger);
        ciel_canvas_text(c, x, y + 42, 340, "Ctrl+Enter to delete. Esc to cancel.", t->muted);
    } else if (form)
        paint_form(c, w / 2 - 182, h / 2 - 107);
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
            if (mib < 4 || mib > rows[selected].free_mib) {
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
    int r = disk_operate(&rows[selected], action, name, mib);
    message = !r ? "Operation completed." : r == CIEL_ERR_FORMAT ?
              "Not empty or unsupported format." : ciel_strerror(r);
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
        ciel_u32(size, rows[selected].free_mib);
        focus(0);
    } else
        request(action);
}

static bool handle(ciel_gui_event_t e)
{
    if (e.type == CIEL_GUI_CLOSE)
        return false;
    bool key = e.type == CIEL_GUI_KEY;
    bool click = e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT;
    int w = ui.width, h = ui.height;
    if (key && e.code == CIEL_KEY_ESCAPE) {
        if (!form)
            return false;
        form = 0;
        message = NULL;
    } else if (w < 508 || h < 358)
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
                                 field ? 4 : form == CREATE ? 12 : sizeof(name), &e))
                message = NULL;
        }
    } else if ((click && e.x >= w - 104 && e.y < 40) || (key && e.code == CIEL_KEY_F5)) {
        message = NULL;
        refresh();
    } else if (click && e.y >= TOP && e.y < TOP + count * ROW) {
        selected = (e.y - TOP) / ROW;
        message = NULL;
    } else if (e.type == CIEL_GUI_MOUSE && e.ch)
        move((int)e.ch > 0 ? -1 : 1);
    else if (key && (e.code == CIEL_KEY_UP || e.code == CIEL_KEY_DOWN))
        move(e.code == CIEL_KEY_UP ? -1 : 1);
    else {
        int cell = (w - 20) / 4;
        for (unsigned i = 0; i < buttons; i++) {
            int x = e.x - 12 - cell * (int)i;
            if ((click && x >= 0 && x < cell - 5 && e.y >= h - 70 && e.y < h - 40) ||
                (key && (e.ch == '1' + i || (!i && e.code == CIEL_KEY_ENTER)))) {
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
    if (ciel_widget_open(&ui, "Disk Manager", 564, 404) < 0)
        return disk_cli(argc, argv);
    ui.on_paint = paint;
    ui.dirty = true;
    ciel_widget_flush(&ui);
    admin = !disk_authorize();
    refresh();
    options();
    ciel_gui_event_t e;
    while (ciel_widget_pump(&ui, &e) == 1 && handle(e)) {
        options();
        ui.dirty = true;
    }
    ciel_widget_close(&ui);
    return 0;
}
