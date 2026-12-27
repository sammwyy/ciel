#ifndef CIEL_VFAT_H
#define CIEL_VFAT_H
#include <ciel/fs/vfs.h>
fs_result_t vfat_next(const fs_node_t *dir, fs_iter_t *it);
fs_result_t vfat_create(fs_node_t *dir, fs_node_t *node);
fs_result_t vfat_remove(fs_node_t *node);
fs_result_t vfat_rename(fs_node_t *node, fs_node_t *dir, const char *name);
#endif
