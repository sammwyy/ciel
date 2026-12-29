#include "internal.h"
#include <ciel/fs/disk.h>
#include <ciel/fs/fat.h>
#include <ciel/fs/partition.h>

typedef struct {
    unsigned skip;
    block_device_t view;
} scan_t;

static bool select_view(block_device_t *view, void *context)
{
    scan_t *scan = context;
    if (scan->skip) {
        scan->skip--;
        return true;
    }
    scan->view = *view;
    return false;
}

static mount_t *mounted(block_device_t *disk, uint64_t start)
{
    for (fs_node_t *n = fs_child(fs_root(), "volumes")->children; n; n = n->next) {
        mount_t *m = n->vnode.mount;
        if (m && (m->device->parent ?: m->device) == disk && m->device->start_lba == start)
            return m;
    }
    return NULL;
}

static int lookup(ciel_disk_info_t *info, scan_t *scan, block_device_t **device)
{
    scan->skip = info->index;
    for (block_device_t *disk = block_device_first(); disk; disk = disk->next_disk) {
        block_device_t *view = disk;
        if (scan->skip) {
            scan->skip--;
            if (!disk->partitioned || disk->protected_disk)
                continue;
            fs_result_t r = partition_scan(disk, select_view, scan);
            if (r || !scan->view.parent)
                continue;
            view = &scan->view;
        }
        *device = view;
        unsigned index = info->index;
        memset(info, 0, sizeof(*info));
        info->index = index;
        info->device = disk->registration;
        info->sector_size = disk->sector_size;
        info->start = view->start_lba;
        info->sectors = view->sector_count;
        info->disk_sectors = disk->sector_count;
        strlcpy(info->name, view->name, sizeof(info->name));
        if (disk->protected_disk) {
            info->flags = CIEL_DISK_PROTECTED;
            if (disk->ciel_installed && !disk->refs)
                info->flags |= CIEL_DISK_INSTALLED;
            return 1;
        }
        if (disk->partitioned && view == disk)
            info->flags |= CIEL_DISK_PARTITIONED;
        if (!disk->refs && !disk->read_only && disk->write && disk->flush && !disk->write_error)
            info->flags |= CIEL_DISK_IDLE;
        mount_t *m = mounted(disk, info->start);
        if (m) {
            strlcpy(info->mount, m->root->name, sizeof(info->mount));
            const char *format = m->fs->name;
            if (m->fs == &fat_fs)
                format = ((fat_t *)m->data)->width == 2 ? "fat16" : "fat32";
            strlcpy(info->filesystem, format, sizeof(info->filesystem));
            disk_identity(m, info);
            if (m->writable)
                info->flags |= CIEL_DISK_WRITABLE;
            if (m->failed || m->needs_recovery)
                info->flags |= CIEL_DISK_RECOVERY;
            else if (!disk->read_only && disk->write && disk->flush &&
                     !m->root->readonly && m->fs->create && m->fs->truncate)
                info->flags |= CIEL_DISK_CAN_WRITE;
        }
        return 1;
    }
    return 0;
}

int disk_list(ciel_disk_info_t *info)
{
    scan_t scan = {0};
    block_device_t *view;
    return lookup(info, &scan, &view);
}

fs_result_t disk_apply(const ciel_disk_request_t *request)
{
    scan_t scan = {0};
    block_device_t *view;
    ciel_disk_info_t now = {.index = request->target.index};
    if (!lookup(&now, &scan, &view) || memcmp(&now, &request->target, sizeof(now)))
        return FS_ERR_REMOVED;
    block_device_t *disk = view->parent ?: view;
    if (disk->protected_disk || disk->removed || disk->write_error)
        return FS_ERR_ACCESS;
    if (disk->busy)
        return FS_ERR_BUSY;
    if (request->name[sizeof(request->name) - 1])
        return FS_ERR_INVAL;
    mount_t *m = mounted(disk, now.start);
    if (request->action == CIEL_DISK_MOUNT) {
        if (m || (now.flags & CIEL_DISK_PARTITIONED))
            return FS_ERR_BUSY;
        fs_result_t r = storage_probe(view, false, &m);
        if (r)
            return r;
        if (m->private_profile) {
            fs_detach(m->root);
            return FS_ERR_ACCESS;
        }
        disk_restore_one(m);
        return FS_OK;
    }
    if (!m || m->private_profile || m->root->parent != fs_child(fs_root(), "volumes"))
        return FS_ERR_ACCESS;
    switch (request->action) {
    case CIEL_DISK_UNMOUNT:
        return storage_unmount(m);
    case CIEL_DISK_WRITE:
    case CIEL_DISK_READONLY:
        if (m->refs)
            return FS_ERR_BUSY;
        if (!(now.flags & CIEL_DISK_CAN_WRITE))
            return FS_ERR_ROFS;
        if (storage_sync(m))
            return FS_ERR_IO;
        if (request->action == CIEL_DISK_WRITE && m->fs->enable_writes) {
            fs_result_t r = m->fs->enable_writes(m);
            if (r)
                return r;
        }
        m->writable = request->action == CIEL_DISK_WRITE;
        return FS_OK;
    case CIEL_DISK_REMEMBER:
        return *request->name ? disk_rule(m, request->name) : FS_ERR_INVAL;
    case CIEL_DISK_FORGET:
        return disk_rule(m, "");
    default:
        return FS_ERR_INVAL;
    }
}

static bool has_partition(block_device_t *view, void *context)
{
    (void)view;
    (void)context;
    return false;
}

unsigned disk_arrival(block_device_t *disk, bool mount)
{
    disk->media_pending = false;
    block_changed();
    if (disk->removed || disk->refs || disk->busy || disk->protected_disk)
        return 0;
    if (!mount) {
        if (install_detect(disk))
            return 0;
        if (disk->sector_size != 2048)
            disk->partitioned = partition_scan(disk, has_partition, NULL) == FS_OK;
        return 0;
    }
    storage_mount_device(disk);
    storage_hide_profiles();
    unsigned count = 0;
    fs_node_t *dir = fs_child(fs_root(), "volumes");
    for (fs_node_t *n = dir->children, *next; n; n = next) {
        next = n->next;
        mount_t *m = n->vnode.mount;
        if (m && (m->device->parent ?: m->device) == disk) {
            disk_restore_one(m);
            count++;
        }
    }
    return count;
}

fs_result_t disk_transfer(block_device_t *d, uint64_t at, unsigned count, void *data, bool write)
{
    if (d->protected_disk || d->removed || d->write_error)
        return FS_ERR_ACCESS;
    if (!count || at >= d->sector_count || count > d->sector_count - at ||
        count > 4096 / d->sector_size)
        return FS_ERR_INVAL;
    if (!write)
        return block_read(d, at, data, count) ? FS_OK : FS_ERR_IO;
    if (d->refs || d->busy)
        return FS_ERR_BUSY;
    if (d->read_only || !d->write || !d->flush)
        return FS_ERR_ROFS;
    if (!at && !block_flush(d))
        return FS_ERR_IO;
    if (!block_write(d, at, data, count) || !block_flush(d)) {
        d->write_error = true;
        return FS_ERR_IO;
    }
    if (!at)
        d->partitioned = partition_scan(d, has_partition, NULL) != FS_ERR_FORMAT;
    return FS_OK;
}

void disk_end_session(void)
{
    for (fs_node_t *n = fs_child(fs_root(), "volumes")->children; n; n = n->next)
        if (n->vnode.mount)
            n->vnode.mount->writable = false;
}
