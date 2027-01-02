#ifndef CIEL_R3_VFS_H
#define CIEL_R3_VFS_H

#include <ciel/types.h>
#include <uapi/ciel/apps.h>

#define FS_NAME_MAX 64
#define FS_PATH_MAX CIEL_PATH_MAX

typedef enum {
    FS_OK = 0,
    FS_ERR_NOENT,
    FS_ERR_EXIST,
    FS_ERR_NOTDIR,
    FS_ERR_ISDIR,
    FS_ERR_INVAL,
    FS_ERR_NOSPC,
    FS_ERR_NOSPACE = FS_ERR_NOSPC,
    FS_ERR_NOMEM,
    FS_ERR_ROFS,
    FS_ERR_IO,
    FS_ERR_ACCESS,
    FS_ERR_LOOP,
    FS_ERR_BUSY,
    FS_ERR_NOTEMPTY,
    FS_ERR_CORRUPT,
    FS_ERR_FORMAT = FS_ERR_CORRUPT,
    FS_ERR_UNSUP,
} fs_result_t;

typedef enum {
    FS_FILE = 1,
    FS_DIR  = 2,
    FS_SYMLINK = 3,
} fs_type_t;

typedef struct block_device {
    struct block_device *parent;
    bool protected_disk;
    bool removed;
    char name[32];
    uint32_t registration;
} block_device_t;

typedef struct mount {
    block_device_t *device;
    bool private_profile;
} mount_t;

typedef struct fs_node {
    char path[FS_PATH_MAX];
    char name[FS_NAME_MAX];
    fs_type_t type;
    uint64_t size;
    uint32_t revision;
    struct {
        uint64_t id;
        mount_t *mount;
        bool multiple_links;
    } vnode;
    struct fs_node *children;
    struct fs_node *next;
} fs_node_t;

typedef struct file {
    fs_node_t *node;
} file_t;

typedef struct {
    int fd;
    unsigned index;
    fs_node_t cur;
} fs_iter_t;

fs_node_t  *fs_root(void);
const char *fs_strerror(fs_result_t r);
fs_result_t fs_resolve(fs_node_t *base, const char *path, fs_node_t **out);
fs_result_t fs_walk(fs_node_t *base, const char *path, bool follow_last, fs_node_t **out);
fs_result_t fs_lookup(fs_node_t *dir, const char *name, fs_node_t **out);
fs_node_t  *fs_child(fs_node_t *dir, const char *name);
fs_result_t fs_mkdir_p(fs_node_t *base, const char *path, fs_node_t **out);
fs_result_t fs_create(fs_node_t *dir, const char *name, fs_node_t **out);
fs_result_t fs_symlink(fs_node_t *dir, const char *name, const char *target);
fs_result_t fs_readlink(fs_node_t *node, char out[FS_PATH_MAX]);
fs_result_t fs_remove(fs_node_t *base, const char *path, bool recursive);
fs_result_t fs_move(fs_node_t *base, const char *src, const char *dst);
fs_result_t fs_replace(const char *path, file_t *expected, const void *data, size_t size);
fs_result_t file_open(fs_node_t *node, unsigned flags, file_t **out);
void        file_close(file_t *file);
bool        fs_read_at(const fs_node_t *node, uint64_t offset, void *buf, size_t len);
fs_result_t fs_write_at(fs_node_t *node, uint64_t offset, const void *buf, size_t len);
fs_node_t  *fs_next(fs_node_t *dir, fs_iter_t *it);
uint32_t    fs_namespace_generation(void);
void        fs_hold(fs_node_t *node);
void        fs_drop(fs_node_t *node);

#endif
