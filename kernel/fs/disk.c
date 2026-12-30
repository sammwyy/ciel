#include "internal.h"
#include <ciel/fs/disk.h>
#include <ciel/fs/fat.h>
#include <ciel/fs/partition.h>
#include <ciel/mm/heap.h>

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

block_device_t *disk_device(uint32_t registration)
{
    for (block_device_t *d = block_device_first(); d; d = d->next_disk)
        if (d->registration == registration)
            return d;
    return NULL;
}

fs_result_t disk_lock(disk_operation_t *op, block_device_t *disk)
{
    if (!disk || disk->removed)
        return FS_ERR_REMOVED;
    if (op->device || disk->operation || disk->busy || disk->media_pending)
        return FS_ERR_BUSY;
    op->device = disk->registration;
    disk->operation = op;
    block_changed();
    return FS_OK;
}

static int lookup(ciel_disk_info_t *info, scan_t *scan, block_device_t **device,
                  const disk_operation_t *op)
{
    scan->skip = info->index;
    for (block_device_t *disk = block_device_first(); disk; disk = disk->next_disk) {
        bool locked = disk->operation && disk->operation != op;
        block_device_t *view = disk;
        if (scan->skip) {
            scan->skip--;
            if (locked || !disk->partitioned || disk->protected_disk)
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
        /* Never walk a partition table another operation is publishing. */
        if (locked)
            info->flags |= CIEL_DISK_LOCKED;
        if (disk->protected_disk) {
            info->flags |= CIEL_DISK_PROTECTED;
            if (install_offline(disk))
                info->flags |= CIEL_DISK_INSTALLED | CIEL_DISK_INSTALLABLE;
            else if (locked && disk->ciel_installed)
                info->flags |= CIEL_DISK_INSTALLED;
            return 1;
        }
        if (disk->partitioned && view == disk)
            info->flags |= CIEL_DISK_PARTITIONED;
        if (!disk->read_only && disk->write && disk->flush && !disk->write_error && !disk->media_pending) {
            if (!locked && !disk->refs)
                info->flags |= CIEL_DISK_IDLE;
            if (view == disk && disk->sector_size == 512)
                info->flags |= CIEL_DISK_INSTALLABLE;
        }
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

int disk_list(ciel_disk_info_t *info, const disk_operation_t *op)
{
    scan_t scan = {0};
    block_device_t *view;
    return lookup(info, &scan, &view, op);
}

/* Match Disk Manager's quick-format guards: clear the boot area, first
 * filesystem header and backup partition table, not the entire payload. */
static fs_result_t remove_install(block_device_t *disk, const char *name)
{
    if (!install_offline(disk) || disk->sector_count < 5 * 2048 || strcmp(name, disk->name))
        return FS_ERR_ACCESS;
    uint8_t *zero = kcalloc(1, 4096);
    if (!zero)
        return FS_ERR_NOMEM;
    disk_operation_t op = {0};
    fs_result_t r = disk_lock(&op, disk);
    if (!r) {
        bool ok = block_flush(disk);
        for (unsigned i = 0; ok && i < 64; i += 8)
            ok = block_write(disk, disk->sector_count - 64 + i, zero, 8);
        for (unsigned i = 2048; ok; i -= 8) {
            ok = block_write(disk, i, zero, 8);
            if (!i)
                break;
        }
        if (ok && block_flush(disk))
            disk->partitioned = disk->protected_disk = disk->ciel_installed = false;
        else
            r = FS_ERR_IO;
        disk_finish(&op);
    }
    kfree(zero);
    return r;
}

fs_result_t disk_apply(const ciel_disk_request_t *request, const disk_operation_t *op)
{
    block_device_t *target = disk_device(request->target.device);
    if (target && target->operation && target->operation != op)
        return FS_ERR_BUSY;
    scan_t scan = {0};
    block_device_t *view;
    ciel_disk_info_t now = {.index = request->target.index};
    if (!lookup(&now, &scan, &view, op) || memcmp(&now, &request->target, sizeof(now)))
        return FS_ERR_REMOVED;
    block_device_t *disk = view->parent ?: view;
    if (request->name[sizeof(request->name) - 1])
        return FS_ERR_INVAL;
    if (request->action == CIEL_DISK_REMOVE_INSTALL && view == disk)
        return remove_install(disk, request->name);
    if (disk->protected_disk || disk->removed || disk->write_error)
        return FS_ERR_ACCESS;
    if (disk->busy)
        return FS_ERR_BUSY;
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
    if (disk->removed || disk->refs || disk->busy || disk->operation || disk->protected_disk)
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
