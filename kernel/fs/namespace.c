#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/kernel.h>

/* Shared namespace. RAM directories own their children; mounted directories
 * cache only resolved names, not the complete contents of a volume. */

static fs_node_t *data_root;
static fs_node_t *system_root;
static fs_node_t *global_apps;
static fs_node_t *live_config;

/* Machine policies are not writable via an ordinary admin app's file
 * descriptors. Use the unprojected volume root or a private RAM directory. */
fs_node_t *vfs_system_config(void)
{
    if (data_root)
        return data_root;
    if (!live_config)
        live_config = fs_mount_new();
    return live_config;
}

void vfs_release_mounts(void)
{
    if (live_config) {
        fs_detach(live_config);
        live_config = NULL;
    }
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

/* Called only after the last process, descriptor and library cache are gone.
 * Keep the system and shared mounts; discard the old home vnode cache, not
 * its disk contents. The private volume is never published under /volumes. */
fs_result_t fs_relogin(int (*login)(fs_node_t *))
{
    if (!account_installed())
        return login(NULL) == 0 ? FS_OK : FS_ERR_ACCESS;
    if (!data_root || data_root->vnode.mount->refs != 1)
        return FS_ERR_BUSY;
    fs_node_t *users = fs_child(fs_root(), "users");
    fs_node_t *config = fs_child(fs_root(), "config");
    fs_node_t *data = fs_child(fs_root(), "data");
    if (!users || !users->children || !config || !data)
        return FS_ERR_CORRUPT;
    fs_detach(users->children);
    const char *volatile_dirs[] = {"tmp", "run"};
    for (unsigned i = 0; i < ARRAY_SIZE(volatile_dirs); i++) {
        fs_node_t *dir = fs_child(fs_root(), volatile_dirs[i]);
        if (dir && !dir->vnode.mount)
            while (dir->children)
                fs_detach(dir->children);
    }
    account_reset();
    fs_result_t r = account_load(data_root, login);
    if (r)
        return r;
    const ciel_user_t *user = account_current();
    fs_node_t *home = fs_child(fs_child(data_root, "users"), user->username);
    fs_node_t *apps = fs_child(home, ".apps");
    if (!apps || apps->type != FS_DIR)
        return FS_ERR_CORRUPT;
    vfs_node_unlink(home);
    home->mountpoint = true;
    vfs_node_link(users, home);
    config->readonly = data->readonly = user->gid != CIEL_GROUP_ADMINS;
    return FS_OK;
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

static const char *const system_names[] = {"system", "apps", "tests"};

fs_result_t vfs_check_system(mount_t *m, fs_node_t *dirs[3], bool tests)
{
    fs_node_t *check;
    unsigned count = tests ? 3 : 2;
    if (m->writable || m->refs)
        return FS_ERR_BUSY;
    for (unsigned i = 0; i < count; i++) {
        dirs[i] = fs_child(m->root, system_names[i]);
        if (!dirs[i] || dirs[i]->type != FS_DIR)
            return FS_ERR_INVAL;
    }
    if (fs_resolve(dirs[0], "bin/corebox.elf", &check) || check->type != FS_FILE ||
        fs_resolve(dirs[0], "bin/shell.elf", &check) || check->type != FS_FILE ||
        fs_resolve(dirs[0], "lib", &check) || check->type != FS_DIR)
        return FS_ERR_INVAL;
#ifndef CIEL_CONSOLE_ONLY
    if (fs_resolve(dirs[1], "terminal.app/manifest", &check) || check->type != FS_FILE)
        return FS_ERR_INVAL;
#endif
    return FS_OK;
}

fs_result_t fs_system_root(mount_t *m, bool tests)
{
    if (system_root)
        return FS_ERR_BUSY;
    fs_node_t *dirs[3];
    fs_result_t r = vfs_check_system(m, dirs, tests);
    if (r)
        return r;
    system_root = m->root;
    vfs_node_unlink(system_root);
    m->refs++;
    for (unsigned i = 0; i < (tests ? 3u : 2u); i++) {
        fs_node_t *old = fs_child(fs_root(), system_names[i]);
        if (old)
            fs_detach(old);
        vfs_node_unlink(dirs[i]);
        dirs[i]->mountpoint = true;
        vfs_node_link(fs_root(), dirs[i]);
    }
    return FS_OK;
}

/* Switch personal roots together before the first process starts. The
 * underlying volume is hidden: no second path can bypass /apps policy. */
fs_result_t fs_project(mount_t *m)
{
    const char *const roots[] = { "users", "config", "data", "apps", "shared" };
    fs_node_t *old[5], *dirs[5], *home;
    const ciel_user_t *user = account_current();
    unsigned count = account_installed() ? 5 : 4;
    bool installed = system_root == m->root;
    if (data_root || m->refs != (unsigned)installed || (installed && !account_installed()))
        return FS_ERR_BUSY;
    for (unsigned i = 0; i < count; i++) {
        old[i] = fs_child(fs_root(), roots[i]);
        /* The installed /apps is already published and sealed. Personal
         * packages live under ~/.apps, not in the factory directory. */
        dirs[i] = installed && i == 3 ? old[i] : fs_child(m->root, roots[i]);
        if (!old[i] || !dirs[i] || dirs[i]->type != FS_DIR)
            return FS_ERR_INVAL;
        for (unsigned j = 0; j < i; j++)
            if (fs_same_object(dirs[i], dirs[j]))
                return FS_ERR_CORRUPT;
    }
    home = fs_child(dirs[0], user->username);
    fs_node_t *apps = home ? fs_child(home, ".apps") : NULL;
    if (!apps || apps->type != FS_DIR)
        return FS_ERR_INVAL;
    /* The merged applications directory needs only factory bundle names. */
    if (!installed && old[3]->vnode.mount) {
        fs_iter_t it = {0};
        for (fs_node_t *app; (app = fs_next(old[3], &it)); )
            if (!fs_child(old[3], app->name))
                return FS_ERR_IO;
        if (it.error != FS_ERR_NOENT)
            return it.error;
    }
    data_root = m->root;
    if (installed)
        system_root = NULL; /* transfer the single mount reference */
    else {
        vfs_node_unlink(data_root);
        m->refs++;
        global_apps = dirs[3];
    }
    if (account_installed()) {
        /* Never project the physical users directory. Only this home is
         * reachable, even by commands or loaders that bypass file_open. */
        while (old[0]->children)
            fs_detach(old[0]->children);
        vfs_node_unlink(home);
        home->mountpoint = old[0]->readonly = true;
        vfs_node_link(old[0], home);
        if (user->gid != CIEL_GROUP_ADMINS)
            dirs[1]->readonly = dirs[2]->readonly = true;
    }
    for (unsigned i = account_installed() ? 1 : 0; i < count; i++) {
        if (installed && i == 3)
            continue;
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
