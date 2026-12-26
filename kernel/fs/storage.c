/* Mounted FAT backends keep references to their block device. Partition
 * views therefore live as long as the mount, not just the probe. */

#include <ciel/fs.h>
#include <ciel/heap.h>
#include <ciel/mbr.h>
#include <ciel/printf.h>
#include <ciel/storage.h>
#include <ciel/string.h>

static bool valid_label(char *label)
{
    size_t len = strlen(label);
    while (len && label[len - 1] == ' ')
        label[--len] = 0;
    if (!len || label[0] == '.' || label[0] == ' ' || !kstrcasecmp(label, "NO NAME"))
        return false;
    for (; *label; label++)
        if (*label < 32 || *label > 126 || strchr("/\\:*?\"<>|", *label))
            return false;
    return true;
}

static const filesystem_t *const drivers[] = { &fat_fs };

bool storage_online(const mount_t *m)
{
    for (block_device_t *d = m ? m->device : NULL; d; d = d->parent)
        if (d->removed)
            return false;
    return true;
}

fs_result_t storage_sync(mount_t *m)
{
    if (!storage_online(m))
        return FS_ERR_REMOVED;
    if (!m || !m->writable)
        return FS_OK;
    if (m->fs->sync && m->fs->sync(m) != FS_OK)
        return FS_ERR_IO;
    return block_flush(m->device) && !m->failed ? FS_OK : FS_ERR_IO;
}

fs_result_t storage_unmount(mount_t *m)
{
    if (!m || m->refs)
        return FS_ERR_BUSY;
    if (storage_online(m) && storage_sync(m) != FS_OK)
        return FS_ERR_IO;
    fs_detach(m->root);
    return FS_OK;
}

fs_result_t storage_probe(block_device_t *device, bool writable, mount_t **out)
{
    if (!device || (device->sector_size != 512 && device->sector_size != 4096))
        return FS_ERR_UNSUPPORTED;
    if (writable && (device->read_only || !device->write || !device->flush))
        return FS_ERR_ROFS;
    fs_node_t *mount = fs_mount_new();
    if (!mount)
        return FS_ERR_NOMEM;
    mount_t *v = kcalloc(1, sizeof(*v));
    if (!v) {
        fs_detach(mount);
        return FS_ERR_NOMEM;
    }
    v->root = mount;
    v->writable = writable;
    mount->vnode.mount = v;
    if (device->parent) {
        v->partition = *device;
        device = &v->partition;
    }
    v->device = device;
    (device->parent ?: device)->refs++;
    fs_result_t result = FS_ERR_FORMAT;
    for (unsigned i = 0; i < ARRAY_SIZE(drivers); i++) {
        v->fs = drivers[i];
        result = v->fs->mount(v);
        if (result != FS_ERR_FORMAT)
            break;
    }
    if (result)
        goto fail;

    const char *label = valid_label(v->label) ? v->label : "Storage";
    char name[FS_NAME_MAX], base[FS_NAME_MAX];
    uint32_t id = v->serial;
    if (!id && device->disk_signature)
        id = device->disk_signature ^ device->start_lba;
    fs_node_t *dir = fs_child(fs_root(), "volumes");
    if (id && (label != v->label || fs_child(dir, label)))
        ksnprintf(base, sizeof(base), "%s-%08x", label, id);
    else
        strlcpy(base, label, sizeof(base));
    strlcpy(name, base, sizeof(name));
    for (unsigned i = 2; fs_child(dir, name); i++)
        ksnprintf(name, sizeof(name), "%s-%u", base, i);
    result = FS_ERR_EXIST;
    if (!fs_mount_publish(mount, name))
        goto fail;
    klog("[disk] %s %s (%08x) at /volumes/%s\n", v->fs->name, device->name, id, name);
    if (out)
        *out = v;
    return FS_OK;
fail:
    fs_detach(mount);
    return result;
}

size_t storage_mount_device(block_device_t *device)
{
    if (!device)
        return 0;
    if (storage_probe(device, false, NULL) == FS_OK)
        return 1;

    size_t mounted = 0;
    block_device_t partitions[MBR_MAX_PARTITIONS];
    size_t count = mbr_partitions(device, partitions, ARRAY_SIZE(partitions));
    for (size_t i = 0; i < count; i++) {
        if (storage_probe(&partitions[i], false, NULL) == FS_OK)
            mounted++;
    }
    return mounted;
}
