/* Mounted FAT backends keep references to their block device. Partition
 * views therefore live as long as the mount, not just the probe. */

#include <ciel/fat16.h>
#include <ciel/fat32.h>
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

static bool mount_volume(block_device_t *device)
{
    fs_node_t *mount = fs_mount_new();
    if (!mount)
        return false;
    storage_volume_t *v = kcalloc(1, sizeof(*v));
    if (!v)
        goto fail;
    mount->backend = v;
    mount->backend_release = kfree;
    if (device->parent) {
        v->partition = *device;
        device = &v->partition;
    }
    v->device = device;
    if (!fat16_import(device, mount) && !fat32_import(device, mount))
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
    if (!fs_mount_publish(mount, name))
        goto fail;
    klog("[fat ] mounted %s (%08x) at /volumes/%s\n", device->name, id, name);
    return true;
fail:
    fs_remove_node(mount, true);
    return false;
}

size_t storage_mount_device(block_device_t *device)
{
    if (!device)
        return 0;
    if (mount_volume(device))
        return 1;

    size_t mounted = 0;
    block_device_t partitions[MBR_MAX_PARTITIONS];
    size_t count = mbr_partitions(device, partitions, ARRAY_SIZE(partitions));
    for (size_t i = 0; i < count; i++) {
        if (mount_volume(&partitions[i]))
            mounted++;
    }
    return mounted;
}
