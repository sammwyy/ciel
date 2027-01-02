#include <ciel/api.h>
#include <ciel/fs/vfs.h>
#include <ciel/fs/path.h>
#include <ciel/fs/storage.h>
#include <ciel/lib/string.h>
#include <stdlib.h>
#include <stdio.h>

#define NODE_POOL_SIZE 32

static fs_node_t root_node = { .path = "/", .name = "", .type = FS_DIR };
static fs_node_t node_pool[NODE_POOL_SIZE];
static unsigned node_pool_pos;

static fs_node_t *alloc_node(void)
{
    fs_node_t *n = &node_pool[node_pool_pos];
    node_pool_pos = (node_pool_pos + 1) % NODE_POOL_SIZE;
    memset(n, 0, sizeof(*n));
    return n;
}

fs_node_t *fs_root(void) { return &root_node; }
void fs_hold(fs_node_t *node) { (void)node; }
void fs_drop(fs_node_t *node) { (void)node; }

static fs_result_t map_err(int err)
{
    if (err >= 0)
        return FS_OK;
    switch (err) {
    case CIEL_ERR_NOT_FOUND:    return FS_ERR_NOENT;
    case CIEL_ERR_EXISTS:       return FS_ERR_EXIST;
    case CIEL_ERR_NOT_DIRECTORY:return FS_ERR_NOTDIR;
    case CIEL_ERR_IS_DIRECTORY: return FS_ERR_ISDIR;
    case CIEL_ERR_NO_MEMORY:    return FS_ERR_NOMEM;
    case CIEL_ERR_READ_ONLY:    return FS_ERR_ROFS;
    case CIEL_ERR_ACCESS:       return FS_ERR_ACCESS;
    case CIEL_ERR_BUSY:         return FS_ERR_BUSY;
    case CIEL_ERR_NOT_EMPTY:    return FS_ERR_NOTEMPTY;
    case CIEL_ERR_LOOP:         return FS_ERR_LOOP;
    case CIEL_ERR_IO:           return FS_ERR_IO;
    default:                    return FS_ERR_INVAL;
    }
}

const char *fs_strerror(fs_result_t r)
{
    switch (r) {
    case FS_OK:           return "OK";
    case FS_ERR_NOENT:    return "Not found";
    case FS_ERR_EXIST:    return "Already exists";
    case FS_ERR_NOTDIR:   return "Not a directory";
    case FS_ERR_ISDIR:    return "Is a directory";
    case FS_ERR_NOSPC:    return "No space left";
    case FS_ERR_NOMEM:    return "Out of memory";
    case FS_ERR_ROFS:     return "Read-only filesystem";
    case FS_ERR_IO:       return "I/O error";
    case FS_ERR_ACCESS:   return "Permission denied";
    case FS_ERR_LOOP:     return "Symbolic link loop";
    case FS_ERR_BUSY:     return "Busy";
    case FS_ERR_NOTEMPTY: return "Directory not empty";
    default:              return "Error";
    }
}

bool path_join(const char *dir, const char *name, char *out, size_t cap)
{
    if (!dir || !name || !out || !cap)
        return false;
    if (name[0] == '/') {
        r3_strlcpy(out, name, cap);
        return true;
    }
    size_t dlen = strlen(dir);
    while (dlen > 1 && dir[dlen - 1] == '/')
        dlen--;
    if (dlen == 1 && dir[0] == '/')
        snprintf(out, cap, "/%s", name);
    else
        snprintf(out, cap, "%.*s/%s", (int)dlen, dir, name);
    return true;
}

static void build_path(const fs_node_t *base, const char *path, char out[FS_PATH_MAX])
{
    if (!path || !*path) {
        r3_strlcpy(out, base ? base->path : "/", FS_PATH_MAX);
        return;
    }
    if (path[0] == '/' || !base)
        r3_strlcpy(out, path, FS_PATH_MAX);
    else
        path_join(base->path, path, out, FS_PATH_MAX);
}

const char *path_basename(const char *path)
{
    if (!path)
        return "";
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

bool path_has_suffix(const char *name, const char *suffix)
{
    if (!name || !suffix)
        return false;
    size_t nlen = strlen(name), slen = strlen(suffix);
    return nlen >= slen && r3_strcasecmp(name + nlen - slen, suffix) == 0;
}

bool path_normalize(const char *path, char *out, size_t cap)
{
    if (!path || !out || !cap)
        return false;
    r3_strlcpy(out, path, cap);
    size_t len = strlen(out);
    while (len > 1 && out[len - 1] == '/')
        out[--len] = '\0';
    return true;
}

static const char *basename_of(const char *path) { return path_basename(path); }

static fs_result_t stat_to_node(const char *full, bool follow, fs_node_t **out)
{
    char cur[FS_PATH_MAX];
    r3_strlcpy(cur, full, sizeof(cur));
    bool is_link = false;
    if (follow) {
        for (int hops = 0; hops < 8; hops++) {
            char target[FS_PATH_MAX];
            if (ciel_readlink(cur, target, sizeof(target)) < 0)
                break;
            if (target[0] == '/') {
                r3_strlcpy(cur, target, sizeof(cur));
            } else {
                char dir[FS_PATH_MAX];
                r3_strlcpy(dir, cur, sizeof(dir));
                char *slash = strrchr(dir, '/');
                if (slash && slash != dir)
                    *slash = '\0';
                else
                    r3_strlcpy(dir, "/", sizeof(dir));
                path_join(dir, target, cur, sizeof(cur));
            }
        }
    } else {
        char target[FS_PATH_MAX];
        is_link = ciel_readlink(cur, target, sizeof(target)) >= 0;
    }

    ciel_dirent_t ent;
    int r = ciel_stat(cur, &ent);
    if (r < 0) {
        if (!is_link)
            return map_err(r);
        memset(&ent, 0, sizeof(ent));
        ent.type = CIEL_DIRENT_SYMLINK;
    }
    fs_node_t *n = alloc_node();
    r3_strlcpy(n->path, cur, sizeof(n->path));
    r3_strlcpy(n->name, basename_of(cur), sizeof(n->name));
    n->type = is_link ? FS_SYMLINK :
              ent.type == CIEL_DIRENT_DIR ? FS_DIR :
              ent.type == CIEL_DIRENT_SYMLINK ? FS_SYMLINK : FS_FILE;
    n->size = ent.size;
    if (out)
        *out = n;
    return FS_OK;
}

fs_result_t fs_walk(fs_node_t *base, const char *path, bool follow_last, fs_node_t **out)
{
    char full[FS_PATH_MAX];
    build_path(base, path, full);
    return stat_to_node(full, follow_last, out);
}

fs_result_t fs_resolve(fs_node_t *base, const char *path, fs_node_t **out)
{
    return fs_walk(base, path, false, out);
}

fs_result_t fs_lookup(fs_node_t *dir, const char *name, fs_node_t **out)
{
    return fs_walk(dir, name, false, out);
}

fs_node_t *fs_child(fs_node_t *dir, const char *name)
{
    fs_node_t *out = NULL;
    return fs_walk(dir, name, true, &out) == FS_OK ? out : NULL;
}

fs_result_t fs_mkdir_p(fs_node_t *base, const char *path, fs_node_t **out)
{
    char full[FS_PATH_MAX];
    build_path(base, path, full);
    char cur[FS_PATH_MAX];
    r3_strlcpy(cur, full, sizeof(cur));
    for (char *p = cur + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)ciel_mkdir(cur);
            *p = '/';
        }
    }
    int r = ciel_mkdir(cur);
    if (r < 0 && r != CIEL_ERR_EXISTS)
        return map_err(r);
    return stat_to_node(full, true, out);
}

fs_result_t fs_create(fs_node_t *dir, const char *name, fs_node_t **out)
{
    char full[FS_PATH_MAX];
    build_path(dir, name, full);
    int fd = ciel_open_flags(full, CIEL_O_WRONLY | CIEL_O_CREAT | CIEL_O_TRUNC);
    if (fd < 0)
        return map_err(fd);
    ciel_close(fd);
    return stat_to_node(full, true, out);
}

fs_result_t fs_symlink(fs_node_t *dir, const char *name, const char *target)
{
    char full[FS_PATH_MAX];
    build_path(dir, name, full);
    return map_err(ciel_symlink(target, full));
}

fs_result_t fs_readlink(fs_node_t *node, char out[FS_PATH_MAX])
{
    if (!node || !out)
        return FS_ERR_INVAL;
    int r = ciel_readlink(node->path, out, FS_PATH_MAX);
    return r < 0 ? map_err(r) : FS_OK;
}

fs_result_t fs_remove(fs_node_t *base, const char *path, bool recursive)
{
    char full[FS_PATH_MAX];
    build_path(base, path, full);
    if (recursive)
        return map_err(ciel_fs_action(CIEL_FS_REMOVE_TREE, full, NULL));
    return map_err(ciel_unlink(full));
}

fs_result_t fs_move(fs_node_t *base, const char *src, const char *dst)
{
    char sfull[FS_PATH_MAX], dfull[FS_PATH_MAX];
    build_path(base, src, sfull);
    build_path(base, dst, dfull);
    return map_err(ciel_rename(sfull, dfull));
}

fs_result_t fs_replace(const char *path, file_t *expected, const void *data, size_t size)
{
    (void)expected;
    return map_err(ciel_replace_file(path, -1, data, (unsigned)size));
}

fs_result_t file_open(fs_node_t *node, unsigned flags, file_t **out)
{
    (void)flags;
    if (!node || !out)
        return FS_ERR_INVAL;
    file_t *f = calloc(1, sizeof(*f));
    if (!f)
        return FS_ERR_NOMEM;
    f->node = node;
    *out = f;
    return FS_OK;
}

void file_close(file_t *file)
{
    free(file);
}

bool fs_read_at(const fs_node_t *node, uint64_t offset, void *buf, size_t len)
{
    if (!node || !buf)
        return false;
    int fd = ciel_open(node->path);
    if (fd < 0)
        return false;
    if (offset && ciel_seek(fd, offset) < 0) {
        ciel_close(fd);
        return false;
    }
    uint8_t *dst = (uint8_t *)buf;
    size_t got = 0;
    while (got < len) {
        int n = ciel_read(fd, dst + got, (unsigned)(len - got));
        if (n <= 0)
            break;
        got += (size_t)n;
    }
    ciel_close(fd);
    return got == len;
}

fs_result_t fs_write_at(fs_node_t *node, uint64_t offset, const void *buf, size_t len)
{
    if (!node || !buf)
        return FS_ERR_INVAL;
    int fd = ciel_open_flags(node->path, CIEL_O_RDWR | CIEL_O_CREAT);
    if (fd < 0)
        return map_err(fd);
    if (offset && ciel_seek(fd, offset) < 0) {
        ciel_close(fd);
        return FS_ERR_IO;
    }
    const uint8_t *src = (const uint8_t *)buf;
    size_t put = 0;
    while (put < len) {
        int n = ciel_write(fd, src + put, (unsigned)(len - put));
        if (n <= 0) {
            ciel_close(fd);
            return n < 0 ? map_err(n) : FS_ERR_IO;
        }
        put += (size_t)n;
    }
    ciel_close(fd);
    if (offset + len > node->size)
        node->size = offset + len;
    return FS_OK;
}

fs_node_t *fs_next(fs_node_t *dir, fs_iter_t *it)
{
    if (!dir || !it)
        return NULL;
    if (!it->index) {
        it->fd = ciel_opendir(dir->path);
        if (it->fd < 0)
            return NULL;
    }
    if (it->fd < 0)
        return NULL;
    ciel_dirent_t ent;
    int r = ciel_readdir(it->fd, &ent);
    if (r <= 0) {
        ciel_close(it->fd);
        it->fd = -1;
        return NULL;
    }
    it->index++;
    memset(&it->cur, 0, sizeof(it->cur));
    path_join(dir->path, ent.name, it->cur.path, sizeof(it->cur.path));
    r3_strlcpy(it->cur.name, ent.name, sizeof(it->cur.name));
    it->cur.type = ent.type == CIEL_DIRENT_DIR ? FS_DIR :
                   ent.type == CIEL_DIRENT_SYMLINK ? FS_SYMLINK : FS_FILE;
    it->cur.size = ent.size;
    return &it->cur;
}

uint32_t fs_namespace_generation(void)
{
    static uint32_t gen;
    return ++gen / 30;
}

fs_result_t storage_sync_all(void)
{
    return ciel_sync() == 0 ? FS_OK : FS_ERR_IO;
}

fs_result_t storage_unmount(void *mount)
{
    (void)mount;
    return FS_ERR_UNSUP;
}

bool storage_profile_persistent(void)
{
    return ciel_ioctl(0, CIEL_IOCTL_PROFILE_PERSISTENT, 0) == 1;
}
