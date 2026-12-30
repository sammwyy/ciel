/* Filesystem mounting over discovered block devices. */
#ifndef CIEL_STORAGE_H
#define CIEL_STORAGE_H

#include <ciel/fs/block.h>
#include <ciel/fs/vfs.h>

/* Discover direct, MBR/EBR and GPT volumes without enabling writes. */
size_t storage_mount_device(block_device_t *device);
void storage_discover(void);

struct mount {
    block_device_t partition;
    block_device_t *device;
    fs_node_t *root;
    const filesystem_t *fs;
    void *data;
    uint32_t serial, refs, device_id;
    uint8_t uuid[16];
    char label[FS_NAME_MAX];
    bool writable, failed, needs_recovery, private_profile, joliet, journaled;
    /* Resume an immediate lookup at the directory record just enumerated.
     * Only cursor values survive across dispatches, never borrowed nodes. */
    struct {
        uint64_t directory, pos;
        uint32_t generation;
        fs_cursor_t cursor;
        char name[FS_NAME_MAX];
    } hint;
};

struct filesystem {
    const char *name;
    fs_result_t (*mount)(mount_t *);
    void (*unmount)(mount_t *);
    fs_result_t (*next)(const fs_node_t *, fs_iter_t *);
    int (*transfer)(fs_node_t *, fs_cursor_t *, uint64_t, void *, size_t, bool);
    fs_result_t (*create)(fs_node_t *, fs_node_t *);
    fs_result_t (*symlink)(fs_node_t *, fs_node_t *, const char *);
    fs_result_t (*link)(fs_node_t *, fs_node_t *, fs_node_t *);
    fs_result_t (*truncate)(fs_node_t *, uint64_t);
    fs_result_t (*remove)(fs_node_t *);
    fs_result_t (*rename)(fs_node_t *, fs_node_t *, const char *);
    fs_result_t (*swap_contents)(fs_node_t *, fs_node_t *);
    fs_result_t (*sync)(mount_t *);
    fs_result_t (*enable_writes)(mount_t *);
    bool fold_case;
};

extern const filesystem_t ramfs_fs;
/* Installed only while userspace shares resident file pages. All callbacks
 * run on the BSP, never from interrupt or block completion context. */
typedef struct {
    void *(*lookup)(fs_node_t *, uint64_t);
    void (*resize)(fs_node_t *, uint64_t);
    fs_result_t (*sync)(mount_t *);
    bool (*busy)(fs_node_t *);
} fs_pages_t;
extern const fs_pages_t *fs_pages;
fs_result_t storage_flush(mount_t *mount);
void ramfs_release(fs_node_t *node);
extern const filesystem_t fat_fs;
extern const filesystem_t exfat_fs;
extern const filesystem_t ntfs_fs;
bool fs_utf16_name(const uint16_t *units, char *out);
unsigned fs_encode_utf16(const char *name, uint16_t *units);
extern const filesystem_t ext2_fs;
extern const filesystem_t ext4_fs;
extern const filesystem_t iso9660_fs;
extern const filesystem_t udf_fs;
fs_result_t storage_root(const char *command, bool tests);
fs_result_t fs_system_root(mount_t *mount, bool tests);
fs_result_t storage_probe(block_device_t *dev, bool writable, mount_t **out);
fs_result_t storage_unmount(mount_t *mount);
fs_result_t storage_unmount_disk(block_device_t *disk);
fs_result_t storage_sync(mount_t *mount);
bool storage_online(const mount_t *mount);
fs_result_t storage_activate(const char *command_line, int (*login)(fs_node_t *),
                             fs_result_t (*setup)(mount_t *));
void storage_hide_profiles(void);
fs_result_t storage_sync_all(void);
fs_result_t fs_project(mount_t *m);
fs_result_t fs_relogin(int (*login)(fs_node_t *));

#endif /* CIEL_STORAGE_H */
