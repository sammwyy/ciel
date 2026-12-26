#include "internal.h"

/* Shared namespace. RAM directories own their children; mounted directories
 * cache only resolved names, not the complete contents of a volume. */

static fs_node_t *data_root;
static fs_node_t *system_root;
static fs_node_t *global_apps;

void vfs_release_mounts(void)
{
    if (data_root) {
        data_root->vnode.mount->refs--;
        vfs_node_free_tree(data_root);
    }
    data_root = global_apps = NULL;
    if (system_root) {
        system_root->vnode.mount->refs--;
        vfs_node_free_tree(system_root);
        system_root = NULL;
    }
}

bool vfs_is_data_root(const fs_node_t *node)
{
    return node == data_root;
}

bool vfs_is_app_overlay(const fs_node_t *node)
{
    return node == global_apps;
}

/* Populate off-tree so a yielding disk import never exposes writable nodes. */
fs_node_t *fs_mount_new(void)
{
    return vfs_node_alloc("", FS_DIR);
}

bool fs_mount_publish(fs_node_t *mount, const char *name)
{
    fs_node_t *dir = fs_child(fs_root(), "volumes");
    if (!dir || vfs_validate_name(name) != FS_OK || fs_child(dir, name))
        return false;
    strlcpy(mount->name, name, sizeof(mount->name));
    mount->mountpoint = true;
    vfs_node_link(dir, mount);
    return true;
}

fs_result_t fs_system_root(mount_t *m, bool tests)
{
    const char *names[] = { "system", "apps", "tests" };
    fs_node_t *dirs[3], *check;
    unsigned count = tests ? 3 : 2;
    if (system_root || m->writable || m->refs)
        return FS_ERR_BUSY;
    for (unsigned i = 0; i < count; i++) {
        dirs[i] = fs_child(m->root, names[i]);
        if (!dirs[i] || dirs[i]->type != FS_DIR)
            return FS_ERR_INVAL;
    }
    if (fs_resolve(dirs[0], "bin/corebox.elf", &check) || check->type != FS_FILE ||
        fs_resolve(dirs[0], "bin/shell.elf", &check) || check->type != FS_FILE ||
        fs_resolve(dirs[0], "lib", &check) || check->type != FS_DIR ||
        fs_resolve(dirs[1], "terminal.app/manifest", &check) || check->type != FS_FILE)
        return FS_ERR_INVAL;
    system_root = m->root;
    vfs_node_unlink(system_root);
    m->refs++;
    for (unsigned i = 0; i < count; i++) {
        fs_node_t *old = fs_child(fs_root(), names[i]);
        if (old)
            fs_detach(old);
        vfs_node_unlink(dirs[i]);
        dirs[i]->mountpoint = true;
        vfs_node_link(fs_root(), dirs[i]);
    }
    return FS_OK;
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
        old[i] = fs_child(fs_root(), roots[i]);
        dirs[i] = fs_child(m->root, roots[i]);
        if (!old[i] || !dirs[i] || dirs[i]->type != FS_DIR)
            return FS_ERR_INVAL;
        for (unsigned j = 0; j < i; j++)
            if (fs_same_object(dirs[i], dirs[j]))
                return FS_ERR_CORRUPT;
    }
    if (fs_resolve(dirs[0], CIEL_DEFAULT_USER "/.apps", &home) || home->type != FS_DIR)
        return FS_ERR_INVAL;
    /* The merged applications directory needs only factory bundle names. */
    if (old[3]->vnode.mount) {
        fs_iter_t it = {0};
        for (fs_node_t *app; (app = fs_next(old[3], &it)); )
            if (!fs_child(old[3], app->name))
                return FS_ERR_IO;
        if (it.error != FS_ERR_NOENT)
            return it.error;
    }
    data_root = m->root;
    vfs_node_unlink(data_root);
    m->refs++;
    global_apps = dirs[3];
    for (unsigned i = 0; i < 4; i++) {
        vfs_node_unlink(dirs[i]);
        dirs[i]->mountpoint = true;
        if (dirs[i] == global_apps) {
            global_apps->readonly = true;
            while (old[i]->children) {
                fs_node_t *factory = old[i]->children;
                vfs_node_unlink(factory);
                factory->readonly = true;
                factory->mountpoint = true;
                vfs_node_link(global_apps, factory);
            }
        }
        fs_detach(old[i]);
        vfs_node_link(fs_root(), dirs[i]);
    }
    return FS_OK;
}
