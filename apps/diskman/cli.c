#include "diskman.h"

static void out(const char *text)
{
    ciel_write(1, text, strlen(text));
}

static void help(void)
{
    out("diskman list | shell | COMMAND DEVICE [ARGS]\n"
        "  mount | unmount | rw | ro | forget | delete\n"
        "  remember DEVICE NAME\n"
        "  remove-ciel DEVICE   Erase an offline installation and all partitions\n"
        "  media ask | ro | ignore\n"
        "  create DEVICE MIB LABEL [fat16|fat32|ext2|ext4|exfat|ntfs] [full|quick] [mbr|gpt] [--no-mount]\n"
        "  Use device names from list. Unmount all partitions before edits.\n"
        "  FAT16: 4-2047 MiB. FAT32: 33+ MiB. EXT2/4: 4-16777215 MiB.\n"
        "  Use GPT and EXT2/4 beyond 2 TiB. EXT4 journals at 16 MiB.\n"
        "  Defaults: FAT16, full check, mount read-only under /volumes.\n"
        "  Labels: 1-11 uppercase letters, digits or underscores.\n");
}

int disk_authorize(void)
{
    int status;
    while ((status = ciel_ioctl(0, CIEL_IOCTL_DISK_ACCESS, 0)) == CIEL_AGAIN)
        if (ciel_wait_many(NULL, 0, 60) < 0)
            return CIEL_ERR_ACCESS;
    return status;
}

static int line(char *buf, unsigned capacity)
{
    int n = ciel_read(0, buf, capacity - 1);
    if (n <= 0 || buf[n - 1] != '\n')
        return -1;
    buf[n - 1] = 0;
    return n - 1;
}

static int command(int argc, char **argv, bool authorized)
{
    if (argc == 2 && !strcmp(argv[0], "media")) {
        static const char *const policies[] = {"ask", "ro", "ignore"};
        for (int i = 0; i <= CIEL_MEDIA_IGNORE; i++)
            if (!strcmp(argv[1], policies[i]))
                return authorized ? ciel_ioctl(0, CIEL_IOCTL_MEDIA_SET, i) : CIEL_ERR_ACCESS;
        return CIEL_ERR_INVALID;
    }
    static const char *const names[] = {
        "list", "mount", "unmount", "rw", "ro", "remember", "forget", "remove-ciel", "create", "delete"
    };
    unsigned action = 0;
    while (action < sizeof(names) / sizeof(*names) && strcmp(argv[0], names[action]))
        action++;
    if (action == sizeof(names) / sizeof(*names) ||
        (action == CREATE ? (argc < 4 || argc > 8) :
         argc != (!action ? 1 : action == CIEL_DISK_REMEMBER ? 3 : 2)))
        return CIEL_ERR_INVALID;
    if (action && !authorized)
        return CIEL_ERR_ACCESS;
    disk_t disk;
    const ciel_disk_info_t *d = &disk.info;
    for (unsigned index = 0; ; index++) {
        int r = disk_list(index, &disk, authorized);
        if (r != 1)
            return r < 0 ? r : action ? CIEL_ERR_NOT_FOUND : 0;
        if (action) {
            if (!strcmp(argv[1], d->name) ||
                (!strncmp(argv[1], "/volumes/", 9) && *d->mount && !strcmp(argv[1] + 9, d->mount)))
                break;
            continue;
        }
        char mib[11];
        ciel_u32(mib, (d->sectors * d->sector_size) >> 20);
        out(d->start ? "  " : "");
        out(d->name); out("  "); out(mib); out(" MiB  "); out(disk_state(&disk));
        if (*d->mount) {
            out("  "); out(d->filesystem);
            out("  /volumes/"); out(d->mount); out("  "); out(d->identity);
            if (d->flags & CIEL_DISK_SAVED)
                out("  [saved]");
        }
        out("\n");
    }
    format_t format = {0};
    const char *name = NULL;
    if (action == CIEL_DISK_REMOVE_INSTALL) {
        if (!(d->flags & CIEL_DISK_INSTALLED) || !(d->flags & CIEL_DISK_INSTALLABLE))
            return CIEL_ERR_ACCESS;
        char confirm[32];
        out("Erase Ciel, all partitions and personal files. Type "); out(d->name); out(" to confirm: ");
        if (line(confirm, sizeof(confirm)) <= 0 || strcmp(confirm, d->name))
            return CIEL_ERR_ACCESS;
        name = d->name;
    } else if (d->flags & CIEL_DISK_PROTECTED)
        return CIEL_ERR_ACCESS;
    if (action == CREATE) {
        for (const char *p = argv[2]; *p; p++) {
            if (*p < '0' || *p > '9' || format.mib > (UINT32_MAX - (*p - '0')) / 10)
                return CIEL_ERR_INVALID;
            format.mib = format.mib * 10 + *p - '0';
        }
        name = argv[3];
        int i = 4;
        static const char *const formats[] = {"fat16", "fat32", "ext2", "ext4", "exfat", "ntfs"};
        for (unsigned f = 0; f < FORMAT_COUNT; f++)
            if (i < argc && !strcmp(argv[i], formats[f])) {
                format.type = f;
                i++;
                break;
            }
        if (i < argc && (!strcmp(argv[i], "quick") || !strcmp(argv[i], "full"))) {
            format.quick = !strcmp(argv[i], "quick");
            i++;
        }
        format.gpt = disk.gpt || d->disk_sectors > UINT32_MAX;
        if (i < argc && (!strcmp(argv[i], "mbr") || !strcmp(argv[i], "gpt"))) {
            format.gpt = !strcmp(argv[i++], "gpt");
            if ((!disk.blank && format.gpt != disk.gpt) || (!format.gpt && d->disk_sectors > UINT32_MAX))
                return CIEL_ERR_INVALID;
        }
        if (i < argc && !strcmp(argv[i], "--no-mount")) {
            format.skip_mount = true;
            i++;
        }
        if (i != argc)
            return CIEL_ERR_INVALID;
        if (format.quick) {
            char confirm[32];
            out("Quick format can destroy unchecked data. Type the device name to confirm: ");
            if (line(confirm, sizeof(confirm)) <= 0 || strcmp(confirm, d->name))
                return CIEL_ERR_ACCESS;
        }
    } else if (action == CIEL_DISK_REMEMBER)
        name = argv[2];
    else if (action == DELETE_VOLUME) {
        if (!d->start || !disk.managed)
            return CIEL_ERR_ACCESS;
        char confirm[32];
        out("Files will be lost. Type the partition name to delete "); out(d->name); out(": ");
        if (line(confirm, sizeof(confirm)) <= 0 || strcmp(confirm, d->name))
            return CIEL_ERR_ACCESS;
    }
    if (action == CREATE && disk.blank && !format.quick)
        out("Checking the entire disk for existing data before writing...\n");
    int result = disk_operate(&disk, action, name, format, NULL);
    if (!result) {
        out("Done: "); out(d->name); out("\n");
    }
    return result;
}

static int report(int status)
{
    if (status) {
        out("diskman: ");
        out(status == CIEL_ERR_NOT_EMPTY ? "Disk contains data. No changes made." :
            status == MOUNT_FAILED ? "Created but not mounted. Try mount." : ciel_strerror(status));
        out("\n");
    }
    return status != 0;
}

int disk_cli(int argc, char **argv)
{
    if (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "help"))) {
        help();
        return 0;
    }
    bool shell = argc == 1 || !strcmp(argv[1], "shell");
    if (!shell && !strcmp(argv[1], "list"))
        return report(command(argc - 1, argv + 1, false));
    int r = disk_authorize();
    if (!shell)
        return report(r ? r : command(argc - 1, argv + 1, true));
    out(r ? "Disk Manager - view only\n" : "Disk Manager - disk access until exit\n");
    help();
    for (;;) {
        char buf[128], *args[9];
        unsigned count = 0;
        out("diskman> ");
        if (line(buf, sizeof(buf)) < 0)
            return 0;
        for (char *p = buf; *p && count < 9;) {
            if (*p == ' ') {
                p++;
                continue;
            }
            args[count++] = p;
            while (*p && *p != ' ')
                p++;
            if (*p)
                *p++ = 0;
        }
        if (!count)
            continue;
        if (!strcmp(args[0], "exit"))
            return 0;
        if (!strcmp(args[0], "help"))
            help();
        else
            report(command(count, args, !r));
    }
}
