#include "internal.h"
#include <ciel/fs/disk.h>
#include <ciel/lib/printf.h>
#include <ciel/mm/heap.h>

#define CONFIG ".ciel-mounts"
#define LIMIT 16

typedef struct {
    char identity[40], name[32];
} rule_t;

static bool valid_name(const char *name)
{
    if (!*name)
        return false;
    for (; *name; name++)
        if (!(*name >= 'A' && *name <= 'Z') && !(*name >= 'a' && *name <= 'z') &&
            !(*name >= '0' && *name <= '9') && *name != '_' && *name != '-')
            return false;
    return true;
}

static void identity(mount_t *m, char id[40])
{
    static const uint8_t zero[16];
    const block_device_t *d = m->device;
    *id = 0;
    if (m->fs == &ntfs_fs && m->serial) {
        uint32_t high;
        memcpy(&high, m->uuid + 4, sizeof(high));
        ksnprintf(id, 40, "ntfs-%08x%08x", high, m->serial);
        return;
    }
    if (m->fs == &exfat_fs && m->serial) {
        ksnprintf(id, 40, "exfat-%08x", m->serial);
        return;
    }
    if (m->fs == &fat_fs && m->serial) {
        ksnprintf(id, 40, "fat-%08x", m->serial);
        return;
    }
    if (m->fs != &ext2_fs && m->fs != &ext4_fs && m->fs != &fat_fs)
        return;
    bool uuid = (m->fs == &ext2_fs || m->fs == &ext4_fs) && memcmp(m->uuid, zero, 16);
    if (uuid || memcmp(d->guid, zero, 16)) {
        strcpy(id, uuid ? (m->fs == &ext4_fs ? "ext4-" : "ext2-") : "guid-");
        for (unsigned i = 0; i < 16; i++)
            ksnprintf(id + 5 + i * 2, 3, "%02x", uuid ? m->uuid[i] : d->guid[i]);
    } else if (d->parent && d->disk_signature)
        ksnprintf(id, 40, "mbr-%08x-%016llx", d->disk_signature, (unsigned long long)d->start_lba);
}

static bool valid_id(const char *id)
{
    bool mbr = !strncmp(id, "mbr-", 4);
    size_t length = strlen(id);
    unsigned start = 4;
    if (mbr) {
        if (length != 29 || id[12] != '-')
            return false;
    } else if (!strncmp(id, "ntfs-", 5)) {
        if (length != 21)
            return false;
        start = 5;
    } else if (!strncmp(id, "exfat-", 6)) {
        if (length != 14)
            return false;
        start = 6;
    } else if (!strncmp(id, "fat-", 4)) {
        if (length != 12)
            return false;
    } else {
        if (length != 37 || (strncmp(id, "ext2-", 5) && strncmp(id, "ext4-", 5) && strncmp(id, "guid-", 5)))
            return false;
        start = 5;
    }
    for (unsigned i = start; i < length; i++)
        if (!(mbr && i == 12) && !strchr("0123456789abcdef", id[i]))
            return false;
    return true;
}

static bool unique(mount_t *m, const char *id)
{
    for (fs_node_t *n = fs_child(fs_root(), "volumes")->children; n; n = n->next) {
        char other[40];
        if (n->vnode.mount && n->vnode.mount != m) {
            identity(n->vnode.mount, other);
            if (!strcmp(id, other))
                return false;
        }
    }
    return true;
}

static fs_result_t read_rules(fs_node_t *file, rule_t *rules, unsigned *count)
{
    if (file->type != FS_FILE || file->vnode.multiple_links ||
        file->size > LIMIT * sizeof(rule_t) || file->size % sizeof(rule_t))
        return FS_ERR_FORMAT;
    *count = file->size / sizeof(rule_t);
    if (*count && !fs_read_at(file, 0, rules, file->size))
        return FS_ERR_IO;
    for (unsigned i = 0; i < *count; i++) {
        if (rules[i].identity[39] || rules[i].name[31] || !valid_name(rules[i].name) ||
            !valid_id(rules[i].identity))
            return FS_ERR_FORMAT;
        for (unsigned j = 0; j < i; j++)
            if (!strcmp(rules[i].identity, rules[j].identity) || !strcmp(rules[i].name, rules[j].name))
                return FS_ERR_FORMAT;
    }
    return FS_OK;
}

static fs_result_t rules_for(mount_t *m, const char *name, ciel_disk_info_t *info, bool restore)
{
    char id[40];
    identity(m, id);
    if (info)
        strcpy(info->identity, id);
    if (!*id || !unique(m, id))
        return FS_ERR_UNSUPPORTED;
    fs_node_t *dir = vfs_system_config(), *file;
    if (!dir)
        return FS_ERR_NOMEM;
    fs_result_t r = fs_lookup(dir, CONFIG, &file);
    if (r && (r != FS_ERR_NOENT || !name))
        return r;
    rule_t *rules = kcalloc(LIMIT, sizeof(rule_t));
    if (!rules)
        return FS_ERR_NOMEM;
    unsigned count = 0;
    file_t *expected = NULL;
    if (!r && ((r = read_rules(file, rules, &count)) ||
        (name && (r = file_open(file, 0, &expected)))))
        goto out;
    unsigned i = 0;
    while (i < count && strcmp(rules[i].identity, id))
        i++;
    r = FS_OK;
    if (info) {
        if (i < count)
            info->flags |= CIEL_DISK_SAVED;
        goto out;
    }
    if (restore) {
        if (i == count)
            goto out;
        name = rules[i].name;
    }
    fs_node_t *volumes = m->root->parent;
    if (*name) {
        fs_node_t *taken = fs_child(volumes, name);
        if (!valid_name(name) || (taken && taken != m->root)) {
            r = taken ? FS_ERR_EXIST : FS_ERR_INVAL;
            goto out;
        }
        if (strcmp(name, m->root->name) && m->refs) {
            r = FS_ERR_BUSY;
            goto out;
        }
    }
    if (!restore) {
        if (!*name) {
            if (i == count) {
                r = FS_ERR_NOENT;
                goto out;
            }
            rules[i] = rules[--count];
        } else {
            if (i >= LIMIT) {
                r = FS_ERR_NOSPACE;
                goto out;
            }
            for (unsigned j = 0; j < count; j++)
                if (i != j && !strcmp(name, rules[j].name)) {
                    r = FS_ERR_EXIST;
                    goto out;
                }
            if (i == count)
                count++;
            rules[i] = (rule_t){0};
            strcpy(rules[i].identity, id);
            strcpy(rules[i].name, name);
        }
        r = vfs_replace_at(dir, CONFIG, expected, rules, count * sizeof(rule_t));
    }
    if (!r && *name && strcmp(name, m->root->name)) {
        vfs_node_unlink(m->root);
        strcpy(m->root->name, name);
        vfs_node_link(volumes, m->root);
        klog("[disk] %s at /volumes/%s\n", id, name);
    }
out:
    file_close(expected);
    kfree(rules);
    return r;
}

void disk_identity(mount_t *m, ciel_disk_info_t *info)
{
    rules_for(m, NULL, info, false);
}

fs_result_t disk_rule(mount_t *m, const char *name)
{
    return rules_for(m, name, NULL, false);
}

void disk_restore_one(mount_t *m)
{
    if ((m->device->parent ?: m->device)->protected_disk)
        return;
    fs_result_t r = rules_for(m, NULL, NULL, true);
    if (r && r != FS_ERR_NOENT && r != FS_ERR_UNSUPPORTED)
        klog("[disk] %s: skipped saved mount: %s\n", m->device->name, fs_strerror(r));
}

void disk_restore_mounts(void)
{
    fs_node_t *volumes = fs_child(fs_root(), "volumes");
    for (fs_node_t *d = volumes->children, *next; d; d = next) {
        next = d->next;
        if (d->vnode.mount)
            disk_restore_one(d->vnode.mount);
    }
}
