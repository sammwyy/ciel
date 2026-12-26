/* In-memory filesystem implementation.
 *
 * Nodes form an ordinary tree: every directory owns a name-ordered singly
 * linked list of children.  File contents are a heap buffer that grows
 * geometrically.  There is no on-disk representation - the tree lives for
 * the duration of the boot session, which is exactly what the terminal and
 * the file explorer share.
 *
 * This file is also compiled by the host test harness, so it must stay free
 * of any hardware dependency.
 */

#include <ciel/fs.h>
#include <ciel/heap.h>
#include <ciel/storage.h>
#include <ciel/string.h>

static fs_node_t *root;
static fs_node_t *data_root;
static fs_node_t *global_apps;
static size_t     node_count;
static size_t     total_bytes;
static uint32_t   generation;

/* Every structural or content change bumps the generation counter so that
 * open file explorer windows can notice work done from a terminal. */
static void touch_generation(void)
{
    generation++;
}

uint32_t fs_generation(void)
{
    return generation;
}

const char *fs_strerror(fs_result_t err)
{
    switch (err) {
    case FS_OK:              return "success";
    case FS_ERR_NOENT:       return "no such file or directory";
    case FS_ERR_EXIST:       return "file exists";
    case FS_ERR_NOTDIR:      return "not a directory";
    case FS_ERR_ISDIR:       return "is a directory";
    case FS_ERR_NOTEMPTY:    return "directory not empty";
    case FS_ERR_INVAL:       return "invalid argument";
    case FS_ERR_NOMEM:       return "out of memory";
    case FS_ERR_NAMETOOLONG: return "name too long";
    case FS_ERR_LOOP:        return "cannot move a directory into itself";
    case FS_ERR_ROOT:        return "operation not permitted on the root";
    case FS_ERR_ROFS:        return "read-only filesystem";
    case FS_ERR_IO:          return "I/O error";
    case FS_ERR_CORRUPT:     return "damaged filesystem";
    case FS_ERR_FORMAT:      return "unrecognized format";
    case FS_ERR_UNSUPPORTED: return "unsupported operation";
    case FS_ERR_BUSY:        return "object busy";
    case FS_ERR_CROSSDEV:    return "different mounts";
    case FS_ERR_NOSPACE:     return "volume full";
    case FS_ERR_REMOVED:     return "device removed";
    default:                 return "unknown error";
    }
}

/* Node bookkeeping */

static fs_node_t *node_alloc(const char *name, fs_type_t type)
{
    fs_node_t *node = kcalloc(1, sizeof(fs_node_t));
    if (!node)
        return NULL;
    strlcpy(node->name, name, sizeof(node->name));
    node->type     = type;
    node->modified = fs_clock_ms();
    node_count++;
    return node;
}

static void node_free(fs_node_t *node)
{
    mount_t *m = node->vnode.mount;
    if (m && m->root == node) {
        if (m->fs && m->fs->unmount)
            m->fs->unmount(m);
        block_device_t *disk = m->device->parent ? m->device->parent : m->device;
        if (!--disk->refs)
            block_invalidate(disk);
        kfree(m);
    }
    if (node->backend_release && node->backend)
        node->backend_release(node->backend);
    if (node->data && !node->data_borrowed) {
        total_bytes -= node->capacity;
        kfree(node->data);
    }
    node_count--;
    kfree(node);
}

/* Insert into the parent's child list, keeping it sorted by name. */
static void node_link(fs_node_t *dir, fs_node_t *node)
{
    node->parent   = dir;
    fs_node_t **pp = &dir->children;
    while (*pp && strcmp((*pp)->name, node->name) < 0)
        pp = &(*pp)->next;
    node->next = *pp;
    *pp        = node;
    dir->modified = fs_clock_ms();
    touch_generation();
}

static void node_unlink(fs_node_t *node)
{
    fs_node_t *dir = node->parent;
    if (!dir)
        return;
    for (fs_node_t **pp = &dir->children; *pp; pp = &(*pp)->next) {
        if (*pp == node) {
            *pp = node->next;
            break;
        }
    }
    node->next    = NULL;
    node->parent  = NULL;
    dir->modified = fs_clock_ms();
    touch_generation();
}

void fs_hold(fs_node_t *node)
{
    if (node->vnode.mount)
        node->vnode.mount->refs++;
    node->refs++;
}

void fs_drop(fs_node_t *node)
{
    if (node->vnode.mount)
        node->vnode.mount->refs--;
    if (!--node->refs && node->unlinked)
        node_free(node);
}

static void node_free_tree(fs_node_t *node)
{
    fs_node_t *child = node->children;
    while (child) {
        fs_node_t *next = child->next;
        node_free_tree(child);
        child = next;
    }
    node->children = node->parent = node->next = NULL;
    node->unlinked = true;
    if (!node->refs)
        node_free(node);
}

/* Initial tree */

#include "rootfs.h"

static void seed_file(fs_node_t *dir, const char *name, const char *text)
{
    if (!dir)
        return;
    fs_node_t *file = node_alloc(name, FS_FILE);
    if (!file)
        return;
    node_link(dir, file);
    fs_write(file, text, strlen(text));
}

static fs_node_t *seed_dir(fs_node_t *parent, const char *name)
{
    if (!parent)
        return NULL;
    fs_node_t *dir = node_alloc(name, FS_DIR);
    if (!dir)
        return NULL;
    node_link(parent, dir);
    return dir;
}

void fs_init(void)
{
    root = node_alloc("/", FS_DIR);
    if (!root)
        return;

    seed_dir(root, "apps");
    seed_dir(root, "config");
    seed_dir(root, "data");
    seed_dir(root, "volumes");
    seed_dir(root, "run");
    seed_dir(root, "tmp");
    seed_dir(root, "shared");
    fs_node_t *user = seed_dir(seed_dir(root, "users"), CIEL_DEFAULT_USER);
    static const char *const profile[] = {
        "desktop", "documents", "downloads", "pictures", "music", "videos",
        ".apps", ".bin", ".config", ".data", ".cache"
    };
    for (size_t i = 0; i < sizeof(profile) / sizeof(*profile); i++)
        seed_dir(user, profile[i]);

    fs_node_t *docs = seed_dir(seed_dir(root, "system"), "docs");
    seed_file(docs, "README.txt", readme_txt);
    seed_file(docs, "motd.txt", motd_txt);
    seed_file(docs, "help.txt", help_txt);
}

void fs_seal(void)
{
    const char *names[] = { "system", "apps", "volumes", "tests" };
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); i++) {
        fs_node_t *dir = fs_child(root, names[i]);
        if (dir)
            dir->readonly = true;
    }
}

bool fs_writable(const fs_node_t *node)
{
    mount_t *m = node ? node->vnode.mount : NULL;
    if (m && (!m->writable || m->failed || !storage_online(m)))
        return false;
    for (; node && node->vnode.mount == m; node = node->parent)
        if (node->readonly || node->pins)
            return false;
    return true;
}

static bool pinned_tree(const fs_node_t *node)
{
    if (node->pins)
        return true;
    for (fs_node_t *child = node->children; child; child = child->next)
        if (pinned_tree(child))
            return true;
    return false;
}

void fs_shutdown(void)
{
    if (root)
        node_free_tree(root);
    if (data_root)
        node_free_tree(data_root);
    data_root = global_apps = NULL;
    root        = NULL;
    node_count  = 0;
    total_bytes = 0;
}

fs_node_t *fs_root(void)
{
    return root;
}

size_t fs_node_count(void)
{
    return node_count;
}

size_t fs_total_bytes(void)
{
    return total_bytes;
}

/* Lookup */

fs_node_t *fs_next(const fs_node_t *dir, fs_iter_t *it)
{
    if (!dir || dir->type != FS_DIR || it->error)
        return NULL;
    mount_t *m = dir->vnode.mount;
    if (!m || (dir == global_apps && !it->factory_done)) {
        if (it->previous && it->generation != generation) {
            it->error = FS_ERR_BUSY;
            return NULL;
        }
        it->generation = generation;
        fs_node_t *entry = it->previous ? it->previous->next : dir->children;
        while (entry && entry->vnode.mount && !entry->mountpoint)
            entry = entry->next;
        if (entry)
            return it->previous = entry;
        if (!m) {
            it->error = FS_ERR_NOENT;
            return NULL;
        }
        it->factory_done = true;
    }
    if (!storage_online(m)) {
        it->error = FS_ERR_REMOVED;
        return NULL;
    }
    bool shadow;
    do {
        memset(&it->entry, 0, sizeof(it->entry));
        it->entry.vnode.mount = m;
        it->entry.parent = (fs_node_t *)dir;
        it->error = m->fs->next(dir, it);
        shadow = false;
        if (!it->error && dir == global_apps)
            for (fs_node_t *c = dir->children; c; c = c->next)
                if (!c->vnode.mount && !strcmp(c->name, it->entry.name))
                    shadow = true;
    } while (shadow);
    return it->error ? NULL : &it->entry;
}

static bool matches(const fs_node_t *node, const char *name)
{
    mount_t *m = node->vnode.mount;
    if (m && node != m->root && m->fs->fold_case)
        return !kstrcasecmp(node->name, name) ||
               (*node->alias && !kstrcasecmp(node->alias, name));
    return !strcmp(node->name, name);
}

fs_result_t fs_lookup(const fs_node_t *dir, const char *name, fs_node_t **out)
{
    if (!dir || dir->type != FS_DIR)
        return FS_ERR_NOTDIR;
    if (!storage_online(dir->vnode.mount))
        return FS_ERR_REMOVED;
    for (fs_node_t *c = dir->children; c; c = c->next)
        if (matches(c, name)) {
            *out = c;
            return FS_OK;
        }
    if (!dir->vnode.mount)
        return FS_ERR_NOENT;
    fs_iter_t it = {0};
    for (fs_node_t *c; (c = fs_next(dir, &it)); ) {
        if (!matches(c, name))
            continue;
        fs_node_t *cached = node_alloc(c->name, c->type);
        if (!cached)
            return FS_ERR_NOMEM;
        *cached = *c;
        cached->next = dir->children;
        ((fs_node_t *)dir)->children = cached;
        *out = cached;
        return FS_OK;
    }
    return it.error;
}

fs_node_t *fs_child(const fs_node_t *dir, const char *name)
{
    fs_node_t *node;
    return fs_lookup(dir, name, &node) == FS_OK ? node : NULL;
}

size_t fs_child_count(const fs_node_t *dir)
{
    size_t n = 0;
    if (!dir || dir->type != FS_DIR)
        return 0;
    fs_iter_t it = {0};
    while (fs_next(dir, &it))
        n++;
    return n;
}

bool fs_is_ancestor(const fs_node_t *ancestor, const fs_node_t *node)
{
    for (const fs_node_t *n = node; n; n = n->parent)
        if (n == ancestor)
            return true;
    return false;
}

/* Copy the next path component into `out`, returning the position after it. */
static const char *next_component(const char *p, char *out, size_t out_size,
                                  bool *too_long)
{
    size_t n = 0;
    *too_long = false;
    while (*p && *p != '/') {
        if (n + 1 < out_size)
            out[n] = *p;
        else
            *too_long = true;
        n++;
        p++;
    }
    out[n < out_size ? n : out_size - 1] = '\0';
    while (*p == '/')
        p++;
    return p;
}

fs_result_t fs_resolve(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    if (!path || !root)
        return FS_ERR_INVAL;

    fs_node_t *node = (*path == '/') ? root : (cwd ? cwd : root);
    const char *p   = path;
    while (*p == '/')
        p++;

    char component[FS_NAME_MAX];
    while (*p) {
        bool too_long;
        p = next_component(p, component, sizeof(component), &too_long);
        if (too_long)
            return FS_ERR_NAMETOOLONG;
        if (component[0] == '\0' || strcmp(component, ".") == 0)
            continue;
        if (strcmp(component, "..") == 0) {
            node = node->parent ? node->parent : root;
            continue;
        }
        if (node->type != FS_DIR)
            return FS_ERR_NOTDIR;
        fs_result_t r = fs_lookup(node, component, &node);
        if (r != FS_OK)
            return r;
    }

    if (out)
        *out = node;
    return FS_OK;
}

fs_result_t fs_resolve_parent(fs_node_t *cwd, const char *path,
                              fs_node_t **parent, char *name, size_t name_size)
{
    if (!path || !root)
        return FS_ERR_INVAL;

    /* Trim trailing slashes so "a/b/" behaves like "a/b". */
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/')
        len--;
    if (len == 0 || (len == 1 && path[0] == '/'))
        return FS_ERR_ROOT;

    /* Split at the final separator. */
    size_t split = len;
    while (split > 0 && path[split - 1] != '/')
        split--;

    const char *leaf     = path + split;
    size_t      leaf_len = len - split;
    if (leaf_len == 0)
        return FS_ERR_INVAL;
    if (leaf_len >= name_size || leaf_len >= FS_NAME_MAX)
        return FS_ERR_NAMETOOLONG;

    char leaf_buf[FS_NAME_MAX];
    memcpy(leaf_buf, leaf, leaf_len);
    leaf_buf[leaf_len] = '\0';

    fs_node_t *dir = NULL;
    if (split == 0) {
        dir = cwd ? cwd : root;
    } else {
        char prefix[FS_PATH_MAX];
        size_t plen = split;
        if (plen >= sizeof(prefix))
            return FS_ERR_NAMETOOLONG;
        memcpy(prefix, path, plen);
        prefix[plen] = '\0';
        fs_result_t r = fs_resolve(cwd, prefix, &dir);
        if (r != FS_OK)
            return r;
    }

    /* "." and ".." as the final component refer to a directory, not a name. */
    if (strcmp(leaf_buf, ".") == 0 || strcmp(leaf_buf, "..") == 0)
        return FS_ERR_INVAL;
    if (dir->type != FS_DIR)
        return FS_ERR_NOTDIR;

    strlcpy(name, leaf_buf, name_size);
    *parent = dir;
    return FS_OK;
}

size_t fs_path(const fs_node_t *node, char *buf, size_t size)
{
    if (!node || size == 0)
        return 0;

    size_t pos = size - 1;
    buf[pos] = '\0';
    do {
        size_t len = node->parent ? strlen(node->name) : 0;
        if (pos <= len) {
            buf[0] = '\0';
            return 0;
        }
        pos -= len;
        memcpy(buf + pos, node->name, len);
        buf[--pos] = '/';
        node = node->parent;
    } while (node && node->parent);
    memmove(buf, buf + pos, size - pos);
    return size - pos - 1;
}

bool fs_relative_path(const char *path)
{
    if (!path || !*path || strlen(path) >= FS_PATH_MAX)
        return false;
    for (const char *start = path; ; path++) {
        if (*path && *path != '/') {
            if ((unsigned char)*path < 32 || *path == '\\' || *path == ':')
                return false;
            continue;
        }
        size_t n = path - start;
        if (!n || n >= FS_NAME_MAX || (n == 1 && *start == '.') ||
            (n == 2 && !memcmp(start, "..", 2)))
            return false;
        if (!*path)
            return true;
        start = path + 1;
    }
}

/* Creation and removal */

static fs_result_t validate_name(const char *name)
{
    if (name[0] == '\0')
        return FS_ERR_INVAL;
    if (strlen(name) >= FS_NAME_MAX)
        return FS_ERR_NAMETOOLONG;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return FS_ERR_INVAL;
    if (strchr(name, '/'))
        return FS_ERR_INVAL;
    return FS_OK;
}

/* Populate off-tree so a yielding disk import never exposes writable nodes. */
fs_node_t *fs_mount_new(void)
{
    return node_alloc("", FS_DIR);
}

void fs_detach(fs_node_t *node)
{
    node_unlink(node);
    node_free_tree(node);
}

static void trim(fs_node_t *dir)
{
    fs_node_t **p = &dir->children;
    while (*p) {
        fs_node_t *c = *p;
        if (c->children)
            trim(c);
        mount_t *m = c->vnode.mount;
        if (m && !c->mountpoint && c != m->root && !c->refs && !c->pins && !c->children) {
            *p = c->next;
            node_free(c);
        } else {
            p = &c->next;
        }
    }
}

void fs_reclaim(void)
{
    if (root)
        trim(root);
}

bool fs_mount_publish(fs_node_t *mount, const char *name)
{
    fs_node_t *dir = fs_child(root, "volumes");
    if (!dir || validate_name(name) != FS_OK || fs_child(dir, name))
        return false;
    strlcpy(mount->name, name, sizeof(mount->name));
    mount->mountpoint = true;
    node_link(dir, mount);
    return true;
}

/* Switch all four roots together before the first process starts. The
 * underlying volume is hidden: no second path can bypass /apps policy. */
fs_result_t fs_project(mount_t *m)
{
    const char *const roots[] = { "users", "config", "data", "apps" };
    fs_node_t *old[4], *dirs[4], *home;
    if (data_root || m->refs)
        return FS_ERR_BUSY;
    for (unsigned i = 0; i < 4; i++) {
        old[i] = fs_child(root, roots[i]);
        dirs[i] = fs_child(m->root, roots[i]);
        if (!old[i] || !dirs[i] || dirs[i]->type != FS_DIR)
            return FS_ERR_INVAL;
    }
    if (fs_resolve(dirs[0], CIEL_DEFAULT_USER "/.apps", &home) || home->type != FS_DIR)
        return FS_ERR_INVAL;
    data_root = m->root;
    node_unlink(data_root);
    m->refs++;
    global_apps = dirs[3];
    for (unsigned i = 0; i < 4; i++) {
        node_unlink(dirs[i]);
        dirs[i]->mountpoint = true;
        if (dirs[i] == global_apps) {
            global_apps->readonly = true;
            while (old[i]->children) {
                fs_node_t *factory = old[i]->children;
                node_unlink(factory);
                factory->readonly = true;
                node_link(global_apps, factory);
            }
        }
        fs_detach(old[i]);
        node_link(root, dirs[i]);
    }
    return FS_OK;
}

static fs_result_t create_at(fs_node_t *cwd, const char *path, fs_type_t type,
                             fs_node_t **out)
{
    fs_node_t *dir;
    char       name[FS_NAME_MAX];

    fs_result_t r = fs_resolve_parent(cwd, path, &dir, name, sizeof(name));
    if (r != FS_OK)
        return r;
    r = validate_name(name);
    if (r != FS_OK)
        return r;
    if (!fs_writable(dir))
        return FS_ERR_ROFS;
    fs_node_t *existing;
    r = fs_lookup(dir, name, &existing);
    if (r == FS_OK)
        return FS_ERR_EXIST;
    if (r != FS_ERR_NOENT)
        return r;

    fs_node_t *node = node_alloc(name, type);
    if (!node)
        return FS_ERR_NOMEM;
    mount_t *m = dir->vnode.mount;
    if (m) {
        node->vnode.mount = m;
        r = m->fs->create ? m->fs->create(dir, node) : FS_ERR_UNSUPPORTED;
        if (r != FS_OK) {
            node_free(node);
            return r;
        }
    }
    node_link(dir, node);
    if (out)
        *out = node;
    return FS_OK;
}

fs_result_t fs_mkdir(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    return create_at(cwd, path, FS_DIR, out);
}

fs_result_t fs_create(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    return create_at(cwd, path, FS_FILE, out);
}

fs_result_t fs_mkdir_p(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    if (!path || !root)
        return FS_ERR_INVAL;

    fs_node_t  *node = (*path == '/') ? root : (cwd ? cwd : root);
    const char *p    = path;
    while (*p == '/')
        p++;

    char component[FS_NAME_MAX];
    while (*p) {
        bool too_long;
        p = next_component(p, component, sizeof(component), &too_long);
        if (too_long)
            return FS_ERR_NAMETOOLONG;
        if (component[0] == '\0' || strcmp(component, ".") == 0)
            continue;
        if (strcmp(component, "..") == 0) {
            node = node->parent ? node->parent : root;
            continue;
        }
        if (node->type != FS_DIR)
            return FS_ERR_NOTDIR;

        fs_node_t *child;
        fs_result_t r = fs_lookup(node, component, &child);
        if (r == FS_ERR_NOENT)
            r = fs_mkdir(node, component, &child);
        if (r != FS_OK)
            return r;
        node = child;
    }
    if (out)
        *out = node;
    return FS_OK;
}

fs_result_t fs_touch(fs_node_t *cwd, const char *path, fs_node_t **out)
{
    fs_node_t  *node;
    fs_result_t r = fs_resolve(cwd, path, &node);
    if (r == FS_OK) {
        if (!fs_writable(node))
            return FS_ERR_ROFS;
        node->modified = fs_clock_ms();
        if (out)
            *out = node;
        return FS_OK;
    }
    if (r != FS_ERR_NOENT)
        return r;
    return fs_create(cwd, path, out);
}

fs_result_t fs_remove_node(fs_node_t *node, bool recursive)
{
    if (!node)
        return FS_ERR_NOENT;
    if (node == root)
        return FS_ERR_ROOT;
    if (node->mountpoint || !fs_writable(node) || pinned_tree(node))
        return FS_ERR_ROFS;
    mount_t *m = node->vnode.mount;
    if (m) {
        if (node == m->root || node->refs || (node->type == FS_DIR && node->children && pinned_tree(node)))
            return FS_ERR_BUSY;
        if (!m->fs->remove)
            return FS_ERR_UNSUPPORTED;
        fs_result_t r = m->fs->remove(node);
        if (r != FS_OK)
            return r;
    } else if (node->type == FS_DIR && node->children && !recursive)
        return FS_ERR_NOTEMPTY;

    node_unlink(node);
    node_free_tree(node);
    return FS_OK;
}

fs_result_t fs_remove(fs_node_t *cwd, const char *path, bool recursive)
{
    fs_node_t  *node;
    fs_result_t r = fs_resolve(cwd, path, &node);
    if (r != FS_OK)
        return r;
    return fs_remove_node(node, recursive);
}

fs_result_t fs_link(fs_node_t *dir, const char *name, fs_node_t *source)
{
    if (!dir || !source || source->type != FS_FILE || validate_name(name))
        return FS_ERR_INVAL;
    mount_t *m = dir->vnode.mount;
    if (m != source->vnode.mount)
        return FS_ERR_CROSSDEV;
    if (!m || !m->fs->link)
        return FS_ERR_UNSUPPORTED;
    if (!fs_writable(dir) || !fs_writable(source))
        return FS_ERR_ROFS;
    fs_node_t *node;
    fs_result_t r = fs_lookup(dir, name, &node);
    if (r != FS_ERR_NOENT)
        return r ?: FS_ERR_EXIST;
    node = node_alloc(name, FS_FILE);
    if (!node)
        return FS_ERR_NOMEM;
    r = m->fs->link(dir, node, source);
    if (r)
        node_free(node);
    else
        node_link(dir, node);
    return r;
}

fs_result_t fs_rename(fs_node_t *node, const char *new_name)
{
    if (!node)
        return FS_ERR_NOENT;
    if (node == root)
        return FS_ERR_ROOT;
    if (node->mountpoint || !fs_writable(node) || pinned_tree(node))
        return FS_ERR_ROFS;
    fs_result_t r = validate_name(new_name);
    if (r != FS_OK)
        return r;
    if (strcmp(node->name, new_name) == 0)
        return FS_OK;
    if (fs_child(node->parent, new_name))
        return FS_ERR_EXIST;

    fs_node_t *dir = node->parent;
    mount_t *m = node->vnode.mount;
    if (m) {
        if (m->root == node || !m->fs->rename)
            return FS_ERR_UNSUPPORTED;
        r = m->fs->rename(node, dir, new_name);
        if (r != FS_OK)
            return r;
    }
    node_unlink(node);
    strlcpy(node->name, new_name, sizeof(node->name));
    node_link(dir, node);
    node->modified = fs_clock_ms();
    return FS_OK;
}

/* Move and copy */

fs_result_t fs_move(fs_node_t *cwd, const char *src, const char *dst)
{
    fs_node_t  *node;
    fs_result_t r = fs_resolve(cwd, src, &node);
    if (r != FS_OK)
        return r;
    if (node == root)
        return FS_ERR_ROOT;

    fs_node_t *target_dir = NULL;
    char       new_name[FS_NAME_MAX];

    fs_node_t *existing = NULL;
    if (fs_resolve(cwd, dst, &existing) == FS_OK && existing->type == FS_DIR) {
        /* Moving into an existing directory keeps the original name. */
        target_dir = existing;
        strlcpy(new_name, node->name, sizeof(new_name));
        if (fs_child(target_dir, new_name) == node)
            return FS_OK; /* already there */
    } else {
        r = fs_resolve_parent(cwd, dst, &target_dir, new_name,
                              sizeof(new_name));
        if (r != FS_OK)
            return r;
        r = validate_name(new_name);
        if (r != FS_OK)
            return r;
    }

    if (node->mountpoint)
        return FS_ERR_ROFS;
    if (node->vnode.mount != target_dir->vnode.mount)
        return FS_ERR_CROSSDEV;
    if (!fs_writable(node) || pinned_tree(node) || !fs_writable(target_dir))
        return FS_ERR_ROFS;
    if (fs_is_ancestor(node, target_dir))
        return FS_ERR_LOOP;

    fs_node_t *clash = fs_child(target_dir, new_name);
    mount_t *m = node->vnode.mount;
    if (m) {
        if (clash)
            return FS_ERR_EXIST;
        if (node == m->root || !m->fs->rename)
            return FS_ERR_UNSUPPORTED;
        r = m->fs->rename(node, target_dir, new_name);
        if (r != FS_OK)
            return r;
    }
    if (clash && clash != node) {
        if (clash->type == FS_DIR)
            return FS_ERR_EXIST; /* never silently replace a directory */
        if (node->type == FS_DIR)
            return FS_ERR_EXIST;
        fs_remove_node(clash, false); /* overwrite a plain file */
    }

    node_unlink(node);
    strlcpy(node->name, new_name, sizeof(node->name));
    node_link(target_dir, node);
    node->modified = fs_clock_ms();
    return FS_OK;
}

fs_result_t fs_copy_node(fs_node_t *src, fs_node_t *dst_dir,
                         const char *new_name, bool recursive,
                         fs_node_t **out)
{
    if (!src || !dst_dir || dst_dir->type != FS_DIR)
        return FS_ERR_INVAL;
    if (!fs_writable(dst_dir))
        return FS_ERR_ROFS;
    fs_result_t r = validate_name(new_name);
    if (r != FS_OK)
        return r;
    if (src->type == FS_DIR && !recursive)
        return FS_ERR_ISDIR;
    if (src->type == FS_DIR && fs_is_ancestor(src, dst_dir))
        return FS_ERR_LOOP;

    fs_node_t *clash = fs_child(dst_dir, new_name);
    if (clash) {
        if (clash == src)
            return FS_ERR_EXIST;
        if (clash->type == FS_DIR || src->type == FS_DIR)
            return FS_ERR_EXIST;
        fs_remove_node(clash, false);
    }

    fs_node_t *copy;
    r = create_at(dst_dir, new_name, src->type, &copy);
    if (r)
        return r;

    if (src->type == FS_FILE) {
        r = FS_OK;
        file_t *in = NULL, *dest = NULL;
        uint8_t *chunk = kmalloc(1024);
        r = chunk ? file_open(src, 0, &in) : FS_ERR_NOMEM;
        if (!r)
            r = file_open(copy, 1, &dest);
        while (!r) {
            int n = file_read(in, chunk, 1024);
            if (!n)
                break;
            if (n < 0 || file_write(dest, chunk, n) != n)
                r = FS_ERR_IO;
        }
        file_close(in);
        file_close(dest);
        kfree(chunk);
        if (r != FS_OK) {
            fs_remove_node(copy, false);
            return r;
        }
    } else {
        fs_iter_t it = {0};
        for (fs_node_t *child; (child = fs_next(src, &it)); ) {
            r = fs_copy_node(child, copy, child->name, true, NULL);
            it.generation = generation;
            if (r != FS_OK) {
                fs_remove_node(copy, true);
                return r;
            }
        }
        if (it.error != FS_ERR_NOENT)
            return it.error;
    }
    if (out)
        *out = copy;
    return FS_OK;
}

fs_result_t fs_copy(fs_node_t *cwd, const char *src, const char *dst,
                    bool recursive)
{
    fs_node_t  *node;
    fs_result_t r = fs_resolve(cwd, src, &node);
    if (r != FS_OK)
        return r;
    if (node == root)
        return FS_ERR_ROOT;

    fs_node_t *target_dir = NULL;
    char       new_name[FS_NAME_MAX];
    fs_node_t *existing = NULL;

    if (fs_resolve(cwd, dst, &existing) == FS_OK && existing->type == FS_DIR) {
        target_dir = existing;
        strlcpy(new_name, node->name, sizeof(new_name));
    } else {
        r = fs_resolve_parent(cwd, dst, &target_dir, new_name,
                              sizeof(new_name));
        if (r != FS_OK)
            return r;
    }
    if (target_dir == node->parent && strcmp(new_name, node->name) == 0)
        return FS_ERR_EXIST; /* copying a file onto itself */

    return fs_copy_node(node, target_dir, new_name, recursive, NULL);
}

/* File contents */

fs_result_t fs_bind_external(fs_node_t *file, const void *data, size_t len)
{
    if (!fs_writable(file))
        return FS_ERR_ROFS;
    if (!file)
        return FS_ERR_NOENT;
    if (file->type != FS_FILE)
        return FS_ERR_ISDIR;
    if (file->backend || (!data && len))
        return FS_ERR_INVAL;
    if (file->data && !file->data_borrowed) {
        total_bytes -= file->capacity;
        kfree(file->data);
    }
    file->data = (uint8_t *)data;
    file->size = len;
    file->capacity = 0;
    file->data_borrowed = true;
    file->modified = fs_clock_ms();
    file->revision = generation + 1;
    touch_generation();
    return FS_OK;
}

static fs_result_t ensure_capacity(fs_node_t *file, size_t needed)
{
    if (!file->data_borrowed && file->capacity >= needed)
        return FS_OK;

    size_t capacity = file->capacity ? file->capacity : 64;
    size_t minimum = file->data_borrowed && file->size > needed ?
                     file->size : needed;
    while (capacity < minimum) {
        if (capacity > (size_t)-1 / 2)
            return FS_ERR_NOMEM;
        capacity *= 2;
    }

    uint8_t *buf = file->data_borrowed ? kmalloc(capacity) :
                                         krealloc(file->data, capacity);
    if (!buf)
        return FS_ERR_NOMEM;
    if (file->data_borrowed && file->size)
        memcpy(buf, file->data, file->size);
    total_bytes += capacity - file->capacity;
    file->data     = buf;
    file->capacity = capacity;
    file->data_borrowed = false;
    return FS_OK;
}

fs_result_t fs_write(fs_node_t *file, const void *data, size_t len)
{
    if (!fs_writable(file))
        return FS_ERR_ROFS;
    if (!file)
        return FS_ERR_NOENT;
    if (file->type != FS_FILE)
        return FS_ERR_ISDIR;
    if (file->vnode.mount) {
        fs_result_t r = fs_truncate(file, 0);
        return r == FS_OK ? fs_write_at(file, 0, data, len) : r;
    }
    if (file->backend)
        return FS_ERR_INVAL;

    if (len == 0) {
        file->size     = 0;
        file->modified = fs_clock_ms();
        file->revision = generation + 1;
        touch_generation();
        return FS_OK;
    }
    fs_result_t r = ensure_capacity(file, len);
    if (r != FS_OK)
        return r;
    memcpy(file->data, data, len);
    file->size     = len;
    file->modified = fs_clock_ms();
    file->revision = generation + 1;
    touch_generation();
    return FS_OK;
}

fs_result_t fs_append(fs_node_t *file, const void *data, size_t len)
{
    if (!fs_writable(file))
        return FS_ERR_ROFS;
    if (!file)
        return FS_ERR_NOENT;
    if (file->type != FS_FILE)
        return FS_ERR_ISDIR;
    if (file->vnode.mount)
        return fs_write_at(file, file->size, data, len);
    if (file->backend)
        return FS_ERR_INVAL;
    if (len == 0)
        return FS_OK;

    if (len > (size_t)-1 - file->size)
        return FS_ERR_NOMEM;
    fs_result_t r = ensure_capacity(file, file->size + len);
    if (r != FS_OK)
        return r;
    memcpy(file->data + file->size, data, len);
    file->size += len;
    file->modified = fs_clock_ms();
    file->revision = generation + 1;
    touch_generation();
    return FS_OK;
}

fs_result_t fs_write_at(fs_node_t *file, uint64_t offset,
                        const void *data, size_t len)
{
    if (!fs_writable(file))
        return FS_ERR_ROFS;
    if (file && file->vnode.mount) {
        fs_cursor_t cursor = {0};
        int n = fs_transfer(file, &cursor, offset, (void *)data, len, true);
        return n < 0 ? (fs_result_t)-n : (size_t)n == len ? FS_OK : FS_ERR_IO;
    }
    if (!file || file->type != FS_FILE || file->backend ||
        offset > SIZE_MAX || len > SIZE_MAX - offset)
        return FS_ERR_INVAL;
    if (!len)
        return FS_OK;
    size_t size = offset + len;
    fs_result_t result = ensure_capacity(file, size);
    if (result != FS_OK)
        return result;
    if (offset > file->size)
        memset(file->data + file->size, 0, offset - file->size);
    memcpy(file->data + offset, data, len);
    if (size > file->size)
        file->size = size;
    file->modified = fs_clock_ms();
    file->revision = generation + 1;
    touch_generation();
    return FS_OK;
}

fs_result_t fs_write_path(fs_node_t *cwd, const char *path, const void *data,
                          size_t len, bool append)
{
    fs_node_t  *file = NULL;
    fs_result_t r    = fs_resolve(cwd, path, &file);

    if (r == FS_ERR_NOENT) {
        r = fs_create(cwd, path, &file);
        if (r != FS_OK)
            return r;
    } else if (r != FS_OK) {
        return r;
    }
    if (file->type != FS_FILE)
        return FS_ERR_ISDIR;

    return append ? fs_append(file, data, len) : fs_write(file, data, len);
}

const uint8_t *fs_data(const fs_node_t *file)
{
    return file && file->type == FS_FILE ? file->data : NULL;
}

bool fs_image_acquire(fs_node_t *node, size_t limit, fs_image_t *image)
{
    if (!node || node->type != FS_FILE || !node->size || node->size > limit)
        return false;
    *image = (fs_image_t){ .node = node, .size = node->size, .bytes = fs_data(node) };
    if (!image->bytes) {
        image->owned = kmalloc(image->size);
        if (!image->owned || !fs_read_at(node, 0, image->owned, image->size)) {
            kfree(image->owned);
            return false;
        }
        image->bytes = image->owned;
    }
    fs_hold(node);
    node->pins++;
    return true;
}

void fs_image_release(fs_image_t *image)
{
    image->node->pins--;
    fs_drop(image->node);
    kfree(image->owned);
    *image = (fs_image_t){0};
}

bool fs_read_at(const fs_node_t *file, uint64_t offset, void *buffer,
                size_t length)
{
    if (!file || file->type != FS_FILE || (!buffer && length) ||
        offset > file->size || length > file->size - offset)
        return false;
    if (!length)
        return true;
    if (file->vnode.mount) {
        fs_cursor_t cursor = {0};
        int n = fs_transfer((fs_node_t *)file, &cursor, offset, buffer, length, false);
        return n >= 0 && (size_t)n == length;
    }
    if (file->data) {
        memcpy(buffer, file->data + offset, length);
        return true;
    }
    return file->read_at && file->read_at(file, offset, buffer, length);
}

uint64_t fs_size(const fs_node_t *file)
{
    return file ? file->size : 0;
}

uint64_t fs_size_recursive(const fs_node_t *node)
{
    if (!node)
        return 0;
    if (node->type == FS_FILE)
        return node->size;
    uint64_t total = 0;
    fs_iter_t it = {0};
    for (fs_node_t *c; (c = fs_next(node, &it)); )
        total += fs_size_recursive(c);
    return total;
}

fs_result_t fs_truncate(fs_node_t *node, uint64_t size)
{
    if (!node || node->type != FS_FILE)
        return FS_ERR_INVAL;
    if (!fs_writable(node))
        return FS_ERR_ROFS;
    mount_t *m = node->vnode.mount;
    if (m) {
        fs_result_t r = m->fs->truncate ? m->fs->truncate(node, size) : FS_ERR_UNSUPPORTED;
        if (!r)
            node->revision = ++generation;
        return r;
    }
    if (size > SIZE_MAX)
        return FS_ERR_NOMEM;
    if (size > node->size)
        return fs_write_at(node, size - 1, "", 1);
    node->size = size;
    node->revision = ++generation;
    return FS_OK;
}

int fs_transfer(fs_node_t *node, fs_cursor_t *cursor, uint64_t offset,
                void *buffer, size_t size, bool write)
{
    if (!node || node->type != FS_FILE || size > INT32_MAX ||
        (size && !buffer) || offset + size < offset)
        return -FS_ERR_INVAL;
    if (!size)
        return 0;
    mount_t *m = node->vnode.mount;
    if (!storage_online(m))
        return -FS_ERR_REMOVED;
    if (write && !fs_writable(node))
        return -FS_ERR_ROFS;
    if (!m) {
        if (!write)
            return fs_read_at(node, offset, buffer, size) ? (int)size : -FS_ERR_IO;
        fs_result_t r = fs_write_at(node, offset, buffer, size);
        return r ? -(int)r : (int)size;
    }
    int n = m->fs->transfer(node, cursor, offset, buffer, size, write);
    if (write && n > 0)
        node->revision = ++generation;
    return n;
}
