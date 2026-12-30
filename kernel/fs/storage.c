/* Mounted backends keep references to their block device. Partition
 * views therefore live as long as the mount, not just the probe. */

#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/mm/heap.h>
#include <ciel/fs/partition.h>
#include <ciel/lib/printf.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>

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

static const filesystem_t *const drivers[] = {
    &udf_fs, &iso9660_fs, &fat_fs, &exfat_fs, &ntfs_fs, &ext2_fs
};
fs_result_t storage_sync_all(void)
{
    fs_node_t *config = fs_child(fs_root(), "config");
    fs_result_t r = storage_sync(config ? config->vnode.mount : NULL);
    fs_iter_t it = {0};
    fs_node_t *volumes = fs_child(fs_root(), "volumes");
    for (fs_node_t *d; (d = fs_next(volumes, &it)); )
        if (d->vnode.mount && d->vnode.mount->writable && storage_sync(d->vnode.mount))
            r = FS_ERR_IO;
    return r;
}

fs_result_t storage_root(const char *cmd, bool tests)
{
    const char *key = strstr(cmd, "root=");
    if (!key || (key != cmd && key[-1] != ' ') || strstr(key + 5, "root="))
        return FS_ERR_INVAL;
    key += 5;
    bool live = !strncmp(key, "live:", 5);
    bool installed = !strncmp(key, "disk:", 5);
    if (!live && !installed && strncmp(key, "UUID=", 5))
        return FS_ERR_UNSUPPORTED;
    key += 5;
    uint8_t uuid[16] = {0};
    const char digits[] = "0123456789abcdef";
    unsigned nonzero = 0;
    for (unsigned i = 0; i < 32; i++) {
        const char *p = strchr(digits, key[i]);
        if (!key[i] || !p)
            return FS_ERR_INVAL;
        uuid[i/2] = uuid[i/2] * 16 + (p - digits);
        nonzero |= uuid[i/2];
    }
    if (!nonzero || (key[32] && key[32] != ' '))
        return FS_ERR_INVAL;
    mount_t *chosen = NULL, *installed_root = NULL;
    if (installed) {
        const char *profile = strstr(key + 32, " ciel.data=");
        if (!profile || strlen(profile + 11) != 32)
            return FS_ERR_INVAL;
        fs_result_t status = install_mount(key, profile + 11, &installed_root);
        if (status)
            return status;
        fs_node_t *pending;
        if (fs_lookup(installed_root->root, ".ciel-updating", &pending) != FS_ERR_NOENT)
            return FS_ERR_CORRUPT;
    }
    fs_iter_t it = {0};
    fs_node_t *volumes = fs_child(fs_root(), "volumes");
    for (fs_node_t *d; (d = fs_next(volumes, &it)); ) {
        mount_t *m = d->vnode.mount;
        if (!m || (installed ? m != installed_root : m->private_profile))
            continue;
        if (live || installed) {
            char marker[32];
            fs_node_t *id;
            if ((live && m->fs != &iso9660_fs) || fs_resolve(d, "system/live.id", &id) ||
                id->size != sizeof(marker) || !fs_read_at(id, 0, marker, sizeof(marker)) ||
                memcmp(marker, key, sizeof(marker))) {
                if (installed)
                    return FS_ERR_CORRUPT;
                continue;
            }
        } else if (m->fs != &ext2_fs || memcmp(m->uuid, uuid, 16))
            continue;
        if (chosen)
            return FS_ERR_EXIST;
        chosen = m;
    }
    if (!chosen)
        return FS_ERR_NOENT;
    if (chosen->needs_recovery)
        return FS_ERR_CORRUPT;
    fs_result_t r = fs_system_root(chosen, tests);
    if (!r) {
        (chosen->device->parent ?: chosen->device)->protected_disk = true;
        klog("[root] root=%s%.32s via %s (%s, read-only)\n", installed ? "disk:" : live ? "live:" : "UUID=", key,
             chosen->device->name, chosen->fs->name);
    }
    return r;
}

void storage_hide_profiles(void)
{
    /* Unselected account volumes must not be exposed by a Live boot. */
    fs_node_t *volumes = fs_child(fs_root(), "volumes");
    for (fs_node_t *d = volumes->children, *next; d; d = next) {
        next = d->next;
        if (d->vnode.mount && d->vnode.mount->private_profile)
            fs_detach(d);
    }
}

fs_result_t storage_activate(const char *cmd, int (*login)(fs_node_t *),
                             fs_result_t (*setup)(mount_t *))
{
    const char *required = strstr(cmd, "ciel.auth=");
    const char *hex = required ? required : strstr(cmd, "ciel.data=");
    if (!hex)
        return FS_OK;
    hex += strlen("ciel.data=");
    uint8_t uuid[16] = {0};
    unsigned nonzero = 0;
    const char digits[] = "0123456789abcdef";
    for (unsigned i = 0; i < 32; i++) {
        const char *digit = strchr(digits, hex[i]);
        if (!hex[i] || !digit)
            return FS_ERR_INVAL;
        uuid[i / 2] = 16 * uuid[i / 2] + (digit - digits);
        nonzero |= uuid[i / 2];
    }
    if (!nonzero || (hex[32] && hex[32] != ' '))
        return FS_ERR_INVAL;
    fs_node_t *volumes = fs_child(fs_root(), "volumes");
    mount_t *selected = NULL;
    bool installed = strstr(cmd, "root=disk:") != NULL;
    if (installed) {
        /* The system and profile share one mount, already removed from
         * /volumes by fs_system_root. Never substitute another drive. */
        fs_node_t *system = fs_child(fs_root(), "system");
        selected = system ? system->vnode.mount : NULL;
        if (!selected || !selected->device->parent || !selected->device->parent->ciel_installed ||
            memcmp(selected->uuid, uuid, 16))
            return FS_ERR_INVAL;
    }
    fs_iter_t it = {0};
    for (fs_node_t *d; (d = fs_next(volumes, &it)); ) {
        mount_t *m = d->vnode.mount;
        if (!m || (m->fs != &ext2_fs && m->fs != &ext4_fs) || memcmp(m->uuid, uuid, 16))
            continue;
        if (selected)
            return FS_ERR_EXIST;
        selected = m;
    }
    if (!selected)
        return FS_ERR_NOENT;
    block_device_t *dev = selected->device;
    bool journal = selected->fs == &ext4_fs;
    bool initialized = false;
    if ((journal && !selected->journaled) || selected->needs_recovery ||
        dev->read_only || !dev->flush || !dev->write)
        return FS_ERR_ROFS;
    fs_node_t *marker = fs_child(selected->root, ".ciel-data");
    char magic[12];
    if (!marker || marker->size != sizeof(magic) ||
        !fs_read_at(marker, 0, magic, sizeof(magic)))
        return FS_ERR_INVAL;
    if (!memcmp(magic, journal ? "CIEL-JOUR-2\n" : "CIEL-DATA-2\n", sizeof(magic))) {
        fs_result_t status = account_load(selected->root, login);
        if (status)
            return status;
    } else if (installed) {
        if (required || selected->private_profile || !setup ||
            memcmp(magic, journal ? "CIEL-JOUR-0\n" : "CIEL-DATA-0\n", sizeof(magic)))
            return FS_ERR_INVAL;
        if (selected->fs->enable_writes) {
            fs_result_t status = selected->fs->enable_writes(selected);
            if (status)
                return status;
            initialized = true;
        }
        fs_hold(selected->root);
        fs_result_t status = setup(selected);
        fs_drop(selected->root);
        if (status)
            return status;
    } else if (required || selected->private_profile ||
               memcmp(magic, journal ? "CIEL-JOUR-1\n" : "CIEL-DATA-1\n", sizeof(magic)))
        return FS_ERR_INVAL;
    /* Probe and authenticate against the read-only journal overlay first.
     * Only the explicitly selected profile may checkpoint onto the disk. */
    if (selected->fs->enable_writes && !initialized) {
        fs_result_t status = selected->fs->enable_writes(selected);
        if (status)
            return status;
    }
    fs_result_t r = fs_project(selected);
    if (r)
        return r;
    selected->writable = true;
    (dev->parent ?: dev)->protected_disk = true;
    klog("[disk] persistent profile active\n");
    return FS_OK;
}

bool storage_online(const mount_t *m)
{
    for (block_device_t *d = m ? m->device : NULL; d; d = d->parent)
        if (d->removed)
            return false;
    return true;
}

fs_result_t storage_sync(mount_t *m)
{
    fs_result_t r = fs_pages ? fs_pages->sync(m) : FS_OK;
    return r ? r : storage_flush(m);
}

fs_result_t storage_flush(mount_t *m)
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
    if (!m || m->refs || (m->device->parent ?: m->device)->busy)
        return FS_ERR_BUSY;
    if (storage_online(m) && storage_sync(m) != FS_OK)
        return FS_ERR_IO;
    fs_detach(m->root);
    return FS_OK;
}

/* A confirmed whole-disk install may detach public volumes, never a private
 * mount or a live file. Check and flush all siblings before detaching any. */
fs_result_t storage_unmount_disk(block_device_t *disk)
{
    if (disk->protected_disk || disk->parent)
        return FS_ERR_ACCESS;
    if (disk->busy || disk->media_pending)
        return FS_ERR_BUSY;
    if (disk->removed)
        return FS_ERR_REMOVED;
    if (!disk->refs)
        return FS_OK;
    fs_node_t *dir = fs_child(fs_root(), "volumes");
    unsigned found = 0;
    for (fs_node_t *n = dir->children; n; n = n->next) {
        mount_t *m = n->vnode.mount;
        if (!m || (m->device->parent ?: m->device) != disk)
            continue;
        if (m->private_profile)
            return FS_ERR_ACCESS;
        if (m->refs)
            return FS_ERR_BUSY;
        fs_result_t r = storage_sync(m);
        if (r)
            return r;
        found++;
    }
    if (found != disk->refs)
        return FS_ERR_BUSY;
    for (fs_node_t *n = dir->children, *next; n; n = next) {
        next = n->next;
        mount_t *m = n->vnode.mount;
        if (m && (m->device->parent ?: m->device) == disk)
            fs_detach(n);
    }
    block_changed();
    return disk->refs ? FS_ERR_BUSY : FS_OK;
}

fs_result_t storage_probe(block_device_t *device, bool writable, mount_t **out)
{
    if (!device || (device->sector_size != 512 && device->sector_size != 2048 &&
                    device->sector_size != 4096))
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

    if (v->fs == &ext2_fs || v->fs == &ext4_fs || (v->fs == &ntfs_fs && !mount->readonly) ||
        ((v->fs == &fat_fs || v->fs == &exfat_fs) && memcmp(v->uuid, (uint8_t[16]){0}, 16))) {
        fs_node_t *node;
        fs_result_t status = fs_lookup(mount, ".ciel-auth", &node);
        if (status == FS_ERR_NOENT)
            status = fs_lookup(mount, ".ciel-accounts", &node);
        if (status != FS_OK && status != FS_ERR_NOENT) {
            result = status;
            goto fail;
        }
        v->private_profile = status == FS_OK;
        if (v->private_profile || fs_child(mount, ".ciel-data"))
            (device->parent ?: device)->protected_disk = true;
    }

    const char *label = valid_label(v->label) ? v->label :
        valid_label(device->partition_name) ? device->partition_name : "Storage";
    char name[FS_NAME_MAX], base[FS_NAME_MAX];
    uint32_t id = v->serial;
    if (!id)
        memcpy(&id, device->guid, sizeof(id));
    if (!id && device->disk_signature)
        id = device->disk_signature ^ device->start_lba;
    fs_node_t *dir = fs_child(fs_root(), "volumes");
    if (id && (label != v->label || fs_child(dir, label)) && strlen(label) < 43)
        ksnprintf(base, sizeof(base), "%s-%08x", label, id);
    else
        strlcpy(base, label, sizeof(base));
    strlcpy(name, base, sizeof(name));
    for (unsigned i = 2; fs_child(dir, name); i++)
        ksnprintf(name, sizeof(name), "%.52s-%u", base, i);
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

static bool probe_partition(block_device_t *view, void *arg)
{
    size_t *count = arg;
    if (!storage_probe(view, false, NULL))
        (*count)++;
    return true;
}

/* Once at boot, after all root-capable transports have published disks. */
void storage_discover(void)
{
    for (block_device_t *d = block_device_first(); d; d = d->next_disk)
        storage_mount_device(d);
}

size_t storage_mount_device(block_device_t *device)
{
    if (!device)
        return 0;
    if (device->sector_size == 2048)
        return storage_probe(device, false, NULL) == FS_OK;
    if (install_detect(device))
        return device->ciel_iso && storage_probe(device, false, NULL) == FS_OK;
    size_t mounted = 0;
    /* A FAT boot sector can have a signature and boot code in the MBR
     * slots. Recognize its BPB first, except on a protective MBR. */
    uint8_t bpb[16], entries[64];
    if (!block_bytes(device, 0, bpb, sizeof(bpb)) ||
        !block_bytes(device, 446, entries, sizeof(entries)))
        return 0;
    bool protective = false;
    for (unsigned i = 4; i < sizeof(entries); i += 16)
        protective |= entries[i] == 0xee;
    if (!protective && (bpb[0] == 0xeb || bpb[0] == 0xe9) &&
        (!memcmp(bpb + 3, "EXFAT   ", 8) ||
         ((bpb[11] | (unsigned)bpb[12] << 8) == device->sector_size && bpb[13])) &&
        !storage_probe(device, false, NULL))
        return 1;
    fs_result_t table = partition_scan(device, probe_partition, &mounted);
    device->partitioned = table != FS_ERR_FORMAT;
    if (!device->partitioned)
        probe_partition(device, &mounted);
    if (!mounted)
        block_invalidate(device);
    return mounted;
}
