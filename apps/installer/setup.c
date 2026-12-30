#include "setup.h"
#include <ciel/widgets.h>
#include <stdio.h>
#include <string.h>

static ciel_widget_view_t ui;
static ciel_disk_info_t target;
static ciel_image_t image;
static format_data_t format_data;
static unsigned completed, total;
static int error, selected, count, generation;
static bool graphical, review, running, finished;
static char confirmation[sizeof(target.name)];
static ciel_input_edit_t edit;
static const char *status;
static const char *const filesystems[] = {"EXT2", "EXT4", "FAT16", "FAT32", "EXFAT", "NTFS"};
static const char *const tables[] = {"MBR", "GPT"};
static const char *const firmware[] = {"BIOS", "UEFI"};
static const ciel_radios_t firmware_row = {{142, 110, 204, 28}, 2, 4};
static const ciel_radios_t table_row = {{142, 142, 204, 28}, 2, 4};
static const ciel_radios_t root_row = {{110, 174, 430, 28}, CIEL_ROOT_COUNT, 2};

static int request(unsigned action)
{
    image.action = action;
    return ciel_ioctl(0, CIEL_IOCTL_DISK_IMAGE, (uintptr_t)&image);
}

static int authorize(void)
{
    int r;
    while ((r = ciel_ioctl(0, CIEL_IOCTL_DISK_ACCESS, 0)) == CIEL_AGAIN)
        if (ciel_wait_many(NULL, 0, 60) < 0)
            return CIEL_ERR_ACCESS;
    return r;
}

static const char *problem(void)
{
    if (target.flags & CIEL_DISK_LOCKED)
        return "Another operation is using this disk. Waiting for it to finish.";
    if (error == CIEL_ERR_BUSY)
        return "Disk in use. Close open files or wait, then try again.";
    if (error && image.action == CIEL_IMAGE_COMMIT)
        return "Boot or root verification failed. Keep the Live media.";
    if (error == CIEL_ERR_UNSUPPORTED && target.sectors >> 11 > 16777215)
        return "This disk exceeds the supported EXT volume size.";
    if (error == CIEL_ERR_INVALID && format_data) {
        if (image.uefi && !image.gpt)
            return "UEFI requires GPT. Select GPT or switch to BIOS.";
        if (!image.gpt && target.sectors > UINT32_MAX)
            return "MBR cannot address this disk. Select GPT.";
        if (image.filesystem == CIEL_ROOT_EXT4)
            return "Journaled EXT4 requires at least 16 MiB.";
        if (image.filesystem == CIEL_ROOT_FAT16)
            return "FAT16 supports up to 2047 MiB. Select another format.";
        if (image.filesystem == CIEL_ROOT_FAT32)
            return "FAT32 requires 33 MiB to just under 2 TiB.";
        if (image.filesystem == CIEL_ROOT_NTFS)
            return "Ciel NTFS requires 64 MiB to 8 TiB.";
    }
    if (error == CIEL_ERR_UNSUPPORTED)
        return "Start Ciel from the new Live CD or Live USB first.";
    if (error == CIEL_ERR_NO_SPACE)
        return format_data ? "Not enough space to install Ciel." :
                             "Not enough space in Boot or on the system volume.";
    if (error == CIEL_ERR_CORRUPT)
        return "Invalid disk layout or image checksum. Check your media.";
    if (error)
        return ciel_strerror(error);
    if (!count)
        return format_data ? "No writable target disk found. Connect a separate drive." :
                             "No offline Ciel installation found.";
    return NULL;
}

static void plan(unsigned gpt, unsigned filesystem, unsigned uefi)
{
    image = (ciel_image_t){.device = target.device, .gpt = gpt, .filesystem = filesystem, .uefi = uefi};
    error = target.flags & CIEL_DISK_LOCKED ? CIEL_ERR_BUSY : request(CIEL_IMAGE_PLAN);
}

/* A refresh preserves options by registration, never by a reused drive name. */
static void scan(int index, const char *name)
{
    ciel_image_t previous = image;
    unsigned keep = index < 0 ? target.device : 0;
    generation = ciel_ioctl(0, CIEL_IOCTL_DISK_GENERATION, 0);
    count = error = 0;
    target = (ciel_disk_info_t){0};
    image = (ciel_image_t){0};
    for (unsigned i = 0; ; i++) {
        ciel_disk_info_t d = {.index = i};
        int r = ciel_ioctl(0, CIEL_IOCTL_DISK_LIST, (uintptr_t)&d);
        if (r <= 0) {
            error = r;
            break;
        }
        if (d.start || d.sector_size != 512 ||
            !(d.flags & (format_data ? CIEL_DISK_INSTALLABLE : CIEL_DISK_INSTALLED)) ||
            (name && strcmp(name, d.name)))
            continue;
        if (!count || index == count || d.device == keep) {
            target = d;
            selected = count;
        }
        count++;
    }
    if (count && !error) {
        if (target.device == keep)
            plan(previous.gpt, previous.filesystem, previous.uefi);
        else
            plan(target.sectors > UINT32_MAX, CIEL_ROOT_EXT2, 0);
    }
    if (review && (error || !count || memcmp(&previous, &image, sizeof(image))))
        review = false;
}

static void progress(const char *text)
{
    if (!graphical) {
        puts(text);
    } else {
        status = text;
        ui.dirty = true;
        ciel_widget_flush(&ui);
    }
}

static bool show_progress(unsigned done, unsigned count, bool formatting)
{
    (void)formatting;
    ciel_wait_item_t window = {CIEL_WAIT_WINDOW, ui.handle, CIEL_EVENT, 0};
    while (ciel_wait_many(&window, 1, 0) > 0) {
        ciel_gui_event_t e;
        if (ciel_widget_read(&ui, &e) != 1 || e.type == CIEL_GUI_CLOSE)
            return false;
    }
    completed = done;
    total = count;
    ciel_widget_invalidate(&ui, 18, 202, ui.width - 36, 24);
    return !ciel_widget_flush(&ui);
}

static int run_operation(void)
{
    running = true;
    total = image.blocks;
    progress("Checking the Live ISO before writing...");
    int r = request(CIEL_IMAGE_BEGIN);
    while (!r && image.done < image.blocks) {
        r = request(CIEL_IMAGE_VERIFY);
        if (graphical && !r && !show_progress(image.done, image.blocks, false))
            return CIEL_ERR_INTERRUPTED;
    }
    if (!r && format_data) {
        completed = 0;
        progress("Formatting the system and data partition...");
        if (!format_data(&target, &image, graphical ? show_progress : NULL))
            return CIEL_ERR_IO;
    }
    if (!r) {
        completed = 0;
        total = image.blocks;
        progress(format_data ? "Installing system files and apps..." : "Updating system files and apps...");
        do {
            r = request(CIEL_IMAGE_COPY);
            if (graphical && !r && !show_progress(image.done, image.blocks, false))
                return CIEL_ERR_INTERRUPTED;
        } while (!r && image.done < image.blocks);
    }
    if (!r) {
        completed = total;
        progress("Installing Boot and checking the system on disk...");
        r = request(CIEL_IMAGE_COMMIT);
    }
    return r;
}

static int apply(void)
{
    int r = run_operation();
    /* Formatting and cancellation may stop before the kernel commit. */
    if (r)
        ciel_ioctl(0, CIEL_IOCTL_DISK_UNLOCK, 0);
    return r;
}

static const char *warning(void)
{
    if (format_data && (target.flags & CIEL_DISK_INSTALLED))
        return "Erases Ciel, accounts and files. Use Updater to keep them.";
    return format_data ? "Unmounts volumes and erases all partitions and files." :
                         "Updates Ciel in place. Keeps your accounts and files.";
}

static const char *success(void)
{
    return "Shut down, remove the Live media and boot the target.";
}

static void layout(char *line, size_t n)
{
    snprintf(line, n, "%s / %s  |  Boot: %u KiB  |  %s system + data: %u MiB",
             firmware[image.uefi], tables[image.gpt], (image.root_start - image.boot_start) / 2,
             filesystems[image.filesystem], image.root_mib);
}

static int choice(const char *arg, const char *prompt, const char *const *names, unsigned n, unsigned fallback)
{
    char text[20];
    if (!arg) {
        printf("%s [%s]: ", prompt, names[fallback]);
        fflush(stdout);
        int len = ciel_read(0, text, sizeof(text));
        if (len < 1 || text[len - 1] != '\n')
            return -1;
        if (len == 1)
            return fallback;
        text[len-1] = 0;
    } else {
        if (strlen(arg) >= sizeof(text))
            return -1;
        strcpy(text, arg);
    }
    for (char *p = text; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            *p -= 'a' - 'A';
    for (unsigned i = 0; i < n; i++)
        if (!strcmp(text, names[i]))
            return i;
    return -1;
}

static int console(int argc, char **argv)
{
    if (argc != 2 && !(format_data && (argc == 4 || argc == 5))) {
        puts(format_data ? "installer DEVICE [mbr|gpt ext2|ext4|fat16|fat32|exfat|ntfs [bios|uefi]]" : "updater DEVICE");
        return 1;
    }
    error = authorize();
    if (!error)
        scan(0, argv[1]);
    if (format_data && !problem()) {
        puts("UEFI requires GPT, x64 firmware and Secure Boot disabled.");
        puts("NTFS requires Ciel-managed media. Only EXT supports Unix permissions and links.");
        int uefi = argc == 4 ? 0 : choice(argc == 5 ? argv[4] : NULL, "Firmware (BIOS/UEFI)", firmware, 2, 0);
        int table = uefi < 0 ? -1 : argc == 2 && (uefi || target.sectors > UINT32_MAX) ? 1 :
                    choice(argc > 2 ? argv[2] : NULL, "Partition table (MBR/GPT)", tables, 2, 0);
        int fs = table < 0 ? -1 : choice(argc > 2 ? argv[3] : NULL, "System + data (EXT2/EXT4/FAT16/FAT32/exFAT/NTFS)",
                                        filesystems, CIEL_ROOT_COUNT, 0);
        if (fs < 0) {
            puts("Unsupported installation option. No changes made.");
            return 1;
        }
        plan(table, fs, uefi);
    }
    if (problem()) {
        puts(problem());
        return 1;
    }
    char line[100];
    layout(line, sizeof(line));
    printf("%s: %u MiB\n%s\nLive: %s\n", target.name, (unsigned)(target.sectors >> 11), line, image.source);
    if (format_data)
        puts("Create your administrator on first boot.");
    else
        printf("Current: %s\n", image.current);
    puts(warning());
    printf("Type %s to confirm: ", target.name);
    fflush(stdout);
    int n = ciel_read(0, confirmation, sizeof(confirmation));
    if (n < 2 || confirmation[n-1] != '\n')
        return 1;
    confirmation[n-1] = 0;
    if (strcmp(confirmation, target.name))
        return 1;
    error = apply();
    puts(error ? problem() : success());
    return error != 0;
}

static ciel_box_t field(void)
{
    return (ciel_box_t){20, 246, ui.width - 40, 28};
}

static void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    const ciel_gui_theme_t *t = &v->theme;
    int w = v->width, h = v->height;
    char line[100];
    ciel_canvas_fill(c, 0, 0, w, h, t->background);
    ciel_canvas_gradient(c, 0, 0, w, 74, t->accent_light, t->background);
    ciel_canvas_icon(c, format_data ? "disk" : "drive", 16, 12, 48);
    ciel_canvas_text(c, 78, 14, w - 94, format_data ? "Install Ciel" : "Update Ciel", t->foreground);
    ciel_canvas_text(c, 78, 36, w - 94, format_data ? "Bootable system with persistent storage" :
                     "Kernel, drivers, libraries and factory apps", t->muted);
    if (running || finished) {
        ciel_canvas_text(c, 20, 104, w-40, target.name, t->muted);
        ciel_canvas_text(c, 20, 148, w-40, running ? status : error ? "Operation failed" :
                         "Ready to boot", error ? t->danger : t->foreground);
        if (running)
            ciel_canvas_progress(c, 20, 204, w-40, 20, completed, total);
        else {
            ciel_canvas_text(c, 20, 182, w-40, error ? problem() : success(), t->foreground);
            ciel_canvas_button(c, w-128, h-46, 108, 30, error == CIEL_ERR_BUSY ? "Retry" : "Close", true);
        }
        return;
    }
    if (count) {
        const char *state = target.flags & CIEL_DISK_LOCKED ? "  In use" :
                            format_data && (target.flags & CIEL_DISK_INSTALLED) ? "  Ciel installed" :
                            format_data && !(target.flags & CIEL_DISK_IDLE) ? "  Mounted" : "";
        snprintf(line, sizeof(line), "%s  /  %u MiB    (%d of %d)%s", target.name,
                 (unsigned)(target.sectors >> 11), selected+1, count, state);
        ciel_canvas_text(c, 20, 84, w-148, line, t->foreground);
        if (!review && count > 1) {
            ciel_canvas_button(c, w-116, 76, 44, 30, "<", false);
            ciel_canvas_button(c, w-64, 76, 44, 30, ">", false);
        }
    }
    if (format_data && count && !review) {
        ciel_canvas_text(c, 20, 116, 120, "Firmware (B)", t->muted);
        ciel_canvas_radios(c, firmware_row, firmware, image.uefi);
        if (image.uefi)
            ciel_canvas_text(c, 350, 116, w-364, "x64, Secure Boot off", t->muted);
        ciel_canvas_text(c, 20, 148, 120, "Table (T)", t->muted);
        ciel_canvas_radios(c, table_row, tables, image.gpt);
        if (image.uefi || target.sectors > UINT32_MAX)
            ciel_canvas_text(c, 350, 148, w-364, "GPT required", t->muted);
        ciel_canvas_text(c, 20, 180, 88, "Format (F)", t->muted);
        ciel_canvas_radios(c, root_row, filesystems, image.filesystem);
        ciel_canvas_text(c, 20, 207, w-40, image.filesystem == CIEL_ROOT_NTFS ?
                         "Ciel-managed NTFS only. Not a Windows installation." :
                         "Only EXT supports Unix permissions and links.", t->muted);
        if (!problem())
            layout(line, sizeof(line));
        ciel_canvas_text(c, 20, 231, w-40, problem() ?: line, problem() ? t->danger : t->foreground);
        ciel_canvas_text(c, 20, 255, w-40, warning(), t->danger);
    } else if (problem())
        ciel_canvas_text(c, 20, 184, w-40, problem(), t->danger);
    else {
        if (!format_data && !review) {
            snprintf(line, sizeof(line), "Installed: %s", image.current);
            ciel_canvas_text(c, 20, 125, w-40, line, t->muted);
        }
        layout(line, sizeof(line));
        ciel_canvas_text(c, 20, review ? 118 : 161, w-40, line, t->foreground);
        snprintf(line, sizeof(line), "Live ISO: %s", image.source);
        ciel_canvas_text(c, 20, review ? 146 : 189, w-40, line, t->muted);
        if (review) {
            ciel_canvas_text(c, 20, 190, w-40, warning(), format_data ? t->danger : t->foreground);
            snprintf(line, sizeof(line), "Type %s to confirm:", target.name);
            ciel_canvas_text(c, 20, 221, w-40, line, t->foreground);
            ciel_canvas_input(c, field(), confirmation, &edit, true);
        } else {
            ciel_canvas_text(c, 20, 236, w-40, warning(), format_data ? t->danger : t->foreground);
            ciel_canvas_text(c, 20, 263, w-40,
                             "Use only a trusted Live image. Downgrades are possible.", t->muted);
        }
    }
    ciel_canvas_fill(c, 20, h-62, w-40, 1, t->border);
    if (!review)
        ciel_canvas_button(c, 20, h-46, 110, 30, "Refresh", false);
    ciel_canvas_button(c, w-244, h-46, 106, 30, review ? "Back" : "Cancel", false);
    if (!problem() && (!review || !strcmp(confirmation, target.name)))
        ciel_canvas_button(c, w-128, h-46, 108, 30, !review ? "Review" :
                           !format_data ? "Update" : target.flags & CIEL_DISK_INSTALLED ?
                           "Reinstall" : "Install", true);
}

static bool handle(ciel_gui_event_t e)
{
    bool key = e.type == CIEL_GUI_KEY;
    bool click = e.type == CIEL_GUI_MOUSE && e.code == CIEL_GUI_MOUSE_LEFT;
    int w = ui.width, h = ui.height;
    bool footer = click && e.y >= h-46 && e.y < h-16;
    bool accept = (key && e.code == CIEL_KEY_ENTER) || (footer && e.x >= w-128 && e.x < w-20);
    bool back = (key && e.code == CIEL_KEY_ESCAPE) || (footer && e.x >= w-244 && e.x < w-138);
    if (finished && accept && error == CIEL_ERR_BUSY) {
        finished = false;
        scan(-1, NULL);
        return true;
    }
    if (e.type == CIEL_GUI_CLOSE || (back && !review) || (finished && accept))
        return false;
    if (finished)
        return true;
    if (back)
        review = false;
    else if (accept && !problem()) {
        if (!review) {
            review = true;
            confirmation[0] = 0;
            ciel_input_begin(&edit, confirmation, false);
        } else if (!strcmp(confirmation, target.name)) {
            error = apply();
            running = review = false;
            finished = true;
            if (error == CIEL_ERR_INTERRUPTED)
                return false;
        }
    } else if (review)
        ciel_input_event(&edit, field(), confirmation, sizeof(confirmation), &e);
    else if ((key && e.code == CIEL_KEY_F5) || (footer && e.x >= 20 && e.x < 130))
        scan(-1, NULL);
    else if (count) {
        bool minus = click && e.x >= w-116 && e.x < w-72;
        bool plus = click && e.x >= w-64 && e.x < w-20;
        if ((key && (e.code == CIEL_KEY_LEFT || e.code == CIEL_KEY_RIGHT)) ||
            ((minus || plus) && e.y >= 76 && e.y < 106))
            scan((selected + (minus || (key && e.code == CIEL_KEY_LEFT) ? count-1 : 1)) % count, NULL);
        else if (format_data) {
            int boot = click ? ciel_radio_at(firmware_row, e.x, e.y) : -1;
            int table = click ? ciel_radio_at(table_row, e.x, e.y) : -1;
            int fs = click ? ciel_radio_at(root_row, e.x, e.y) : -1;
            if (key && (e.ch == 't' || e.ch == 'T'))
                table = !image.gpt;
            if (key && (e.ch == 'f' || e.ch == 'F'))
                fs = (image.filesystem + 1) % CIEL_ROOT_COUNT;
            if (key && (e.ch == 'b' || e.ch == 'B'))
                boot = !image.uefi;
            if (boot >= 0)
                plan(boot || image.gpt, image.filesystem, boot);
            else if (table >= 0 && !image.uefi && target.sectors <= UINT32_MAX)
                plan(table, image.filesystem, 0);
            else if (fs >= 0)
                plan(image.gpt, fs, image.uefi);
        }
    }
    return true;
}

int setup_main(int argc, char **argv, format_data_t format)
{
    format_data = format;
    if (argc > 1 || ciel_widget_open(&ui, format ? "Ciel Installer" : "Ciel Updater", 556, 368) < 0)
        return console(argc, argv);
    graphical = true;
    ui.on_paint = paint;
    ui.dirty = true;
    ciel_widget_flush(&ui);
    error = authorize();
    if (!error) {
        scan(0, NULL);
        ciel_gui_timer(ui.handle, 500);
    } else
        finished = true;
    ui.dirty = true;
    ciel_gui_event_t e;
    while (ciel_widget_pump(&ui, &e) == 1 && handle(e)) {
        if (e.type == CIEL_GUI_TIMER) {
            if (finished || generation == ciel_ioctl(0, CIEL_IOCTL_DISK_GENERATION, 0))
                continue;
            scan(-1, NULL);
        }
        ui.dirty = true;
    }
    ciel_widget_close(&ui);
    return finished && error ? 1 : 0;
}
