#ifndef CIEL_VFS_INTERNAL_H
#define CIEL_VFS_INTERNAL_H

#include <ciel/fs/vfs.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/watch.h>
#include <uapi/ciel/disk.h>

fs_node_t *vfs_system_config(void);
fs_result_t vfs_replace_at(fs_node_t *dir, const char *path, file_t *expected,
                           const void *data, size_t size);
void disk_identity(mount_t *m, ciel_disk_info_t *info);
fs_result_t disk_rule(mount_t *m, const char *name);
void disk_restore_one(mount_t *m);
bool install_detect(block_device_t *disk);
bool install_offline(const block_device_t *disk);
fs_result_t fs_seed_home(fs_node_t *home);
fs_result_t ext2_make_private(fs_node_t *node);
fs_result_t install_mount(const char *id, const char *profile, mount_t **system);
fs_result_t vfs_check_system(mount_t *m, fs_node_t *dirs[3], bool tests);

uint32_t vfs_touch_generation(void);
fs_node_t *vfs_node_alloc(const char *name, fs_type_t type);
void vfs_node_free(fs_node_t *node);
void vfs_node_link(fs_node_t *dir, fs_node_t *node);
void vfs_node_unlink(fs_node_t *node);
void vfs_node_free_tree(fs_node_t *node);
void vfs_release_mounts(void);
bool vfs_is_data_root(const fs_node_t *node);
bool vfs_is_app_overlay(const fs_node_t *node);
void vfs_modified(fs_node_t *node);
void vfs_notify(fs_node_t *node, unsigned type);
void vfs_end_watches(fs_node_t *dir);
void vfs_invalidate_path(fs_node_t *node);
const char *vfs_next_component(const char *p, char *out, size_t out_size,
                               bool *too_long);
fs_result_t vfs_validate_name(const char *name);
fs_result_t vfs_create_at(fs_node_t *cwd, const char *path, fs_type_t type,
                          fs_node_t **out);

#endif
