#include "internal.h"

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

void fs_init(void)
{
    root = vfs_node_alloc("/", FS_DIR);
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

void fs_shutdown(void)
{
    if (root)
        vfs_node_free_tree(root);
    vfs_release_mounts();
    root = NULL;
}
