#include "internal.h"
#include <ciel/core/accounts.h>
#include <ciel/device/entropy.h>
#include <ciel/kernel.h>
#include <uapi/ciel/errors.h>

#include "rootfs.h"

static fs_node_t *root;

/* Initial tree */

static void seed_file(fs_node_t *dir, const char *name, const char *text)
{
    if (!dir)
        return;
    fs_node_t *file = vfs_node_alloc(name, FS_FILE);
    if (!file)
        return;
    vfs_node_link(dir, file);
    fs_write(file, text, strlen(text));
}

static fs_node_t *seed_dir(fs_node_t *parent, const char *name)
{
    if (!parent)
        return NULL;
    fs_node_t *dir = vfs_node_alloc(name, FS_DIR);
    if (!dir)
        return NULL;
    vfs_node_link(parent, dir);
    return dir;
}

fs_result_t fs_seed_home(fs_node_t *home)
{
    static const char *const profile[] = {
        "desktop", "documents", "downloads", "pictures", "music", "videos",
        ".apps", ".bin", ".config", ".data", ".cache", ".fonts"
    };
    if (!home)
        return FS_ERR_NOMEM;
    for (size_t i = 0; i < sizeof(profile) / sizeof(*profile); i++) {
        fs_result_t r = fs_mkdir(home, profile[i], NULL);
        if (r)
            return r;
    }
    return FS_OK;
}

void fs_init(void)
{
    root = vfs_node_alloc("/", FS_DIR);
    if (!root)
        return;

    seed_dir(root, "apps");
    seed_dir(root, "config");
    fs_node_t *data = seed_dir(root, "data");
    if (data)
        seed_dir(data, "fonts");
    seed_dir(root, "volumes");
    seed_dir(root, "run");
    seed_dir(root, "tmp");
#ifndef CIEL_HOST
    fs_node_t *dev = seed_dir(root, "dev");
    if (dev) {
        dev->readonly = true;
        fs_node_t *random = vfs_node_alloc("urandom", FS_FILE);
        if (random) {
            random->readonly = true;
            random->read_stream = kernel_random;
            vfs_node_link(dev, random);
        }
    }
#endif
    seed_dir(root, "shared");
    fs_node_t *user = seed_dir(seed_dir(root, "users"), account_current()->username);
    fs_seed_home(user);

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

int fs_public_error(fs_result_t err)
{
    static const int8_t errors[] = {
        [FS_ERR_NOENT] = CIEL_ERR_NOT_FOUND, [FS_ERR_EXIST] = CIEL_ERR_EXISTS,
        [FS_ERR_NOTDIR] = CIEL_ERR_NOT_DIRECTORY, [FS_ERR_ISDIR] = CIEL_ERR_IS_DIRECTORY,
        [FS_ERR_NOTEMPTY] = CIEL_ERR_NOT_EMPTY, [FS_ERR_INVAL] = CIEL_ERR_INVALID,
        [FS_ERR_NOMEM] = CIEL_ERR_NO_MEMORY, [FS_ERR_NAMETOOLONG] = CIEL_ERR_NAME_TOO_LONG,
        [FS_ERR_LOOP] = CIEL_ERR_LOOP, [FS_ERR_ROOT] = CIEL_ERR_ACCESS,
        [FS_ERR_ROFS] = CIEL_ERR_READ_ONLY, [FS_ERR_IO] = CIEL_ERR_IO,
        [FS_ERR_CORRUPT] = CIEL_ERR_CORRUPT, [FS_ERR_FORMAT] = CIEL_ERR_FORMAT,
        [FS_ERR_UNSUPPORTED] = CIEL_ERR_UNSUPPORTED, [FS_ERR_BUSY] = CIEL_ERR_BUSY,
        [FS_ERR_CROSSDEV] = CIEL_ERR_CROSS_DEVICE, [FS_ERR_NOSPACE] = CIEL_ERR_NO_SPACE,
        [FS_ERR_REMOVED] = CIEL_ERR_DEVICE_REMOVED,
        [FS_ERR_ACCESS] = CIEL_ERR_ACCESS,
    };
    if (err == FS_OK)
        return 0;
    return (unsigned)err < ARRAY_SIZE(errors) && errors[err] ? errors[err] : CIEL_ERR_IO;
}

fs_node_t *fs_root(void)
{
    return root;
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
    case FS_ERR_LOOP:        return "directory or symbolic link cycle";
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
    case FS_ERR_ACCESS:      return "access denied";
    default:                 return "unknown error";
    }
}

void fs_shutdown(void)
{
    if (root)
        vfs_node_free_tree(root);
    vfs_release_mounts();
    account_reset();
    root = NULL;
}
