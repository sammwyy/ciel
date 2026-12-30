#include <ciel/api.h>
#include <ciel/disk.h>
#include <ciel/string.h>

int main(int argc, char **argv)
{
    if (argc != 2)
        return 1;
    ciel_disk_request_t request = {.action = CIEL_DISK_UNMOUNT};
    ciel_disk_info_t *d = &request.target;
    unsigned reserved = 0, matched = 0;
    for (unsigned i = 0; i < 16; i++) {
        d->index = i;
        int r = ciel_ioctl(0, CIEL_IOCTL_DISK_LIST, (uintptr_t)d);
        if (!r)
            break;
        if (r != 1 || !d->device || !d->sector_size || !d->sectors)
            return 2;
        if (ciel_ioctl(0, CIEL_IOCTL_DISK_APPLY, (uintptr_t)&request) != CIEL_ERR_ACCESS ||
            ciel_ioctl(0, CIEL_IOCTL_DISK_ACCESS, 0) != CIEL_ERR_ACCESS ||
            ciel_ioctl(0, CIEL_IOCTL_DISK_LOCK, d->device) != CIEL_ERR_ACCESS ||
            ciel_ioctl(0, CIEL_IOCTL_DISK_UNLOCK, 0) != CIEL_ERR_ACCESS ||
            ciel_ioctl(0, CIEL_IOCTL_DISK_WRITE, 0) != CIEL_ERR_ACCESS ||
            ciel_ioctl(0, CIEL_IOCTL_DISK_READ, 0) != CIEL_ERR_ACCESS)
            return 3;
        if (d->flags & CIEL_DISK_PROTECTED) {
            if (*d->mount || (d->flags & CIEL_DISK_IDLE))
                return 4;
            reserved++;
            continue;
        }
        if (!strcmp(argv[1], "empty")) {
            if (d->start || !(d->flags & CIEL_DISK_IDLE))
                return 5;
            matched++;
        } else if (!strcmp(d->mount, "Work")) {
            const char path[] = "/volumes/Work/test.txt";
            if (!(d->flags & CIEL_DISK_SAVED) || strncmp(d->identity, "fat-", 4) ||
                ciel_fs_action(CIEL_FS_UNMOUNT, "/volumes/Work", NULL) != CIEL_ERR_ACCESS)
                return 6;
            if (!strcmp(argv[1], "write")) {
                if (!(d->flags & CIEL_DISK_WRITABLE) || ciel_replace_file(path, -1, "ciel", 4))
                    return 7;
            } else {
                int fd = ciel_open(path);
                char buf[4];
                if (d->flags & CIEL_DISK_WRITABLE || fd < 0 || ciel_read(fd, buf, 4) != 4 ||
                    memcmp(buf, "ciel", 4) || ciel_open_flags(path, CIEL_O_WRONLY) != CIEL_ERR_READ_ONLY)
                    return 8;
                ciel_close(fd);
            }
            matched++;
        }
    }
    return reserved == 2 && matched == 1 ? 0 : 9;
}
