#include <errno.h>
#include <sys/stat.h>
#include "box.h"

int cmd_pwd(int argc, char **argv)
{
    (void)argv;
    char path[CIEL_PATH_MAX] = {0};
    if (argc != 1)
        return 2;
    return !getcwd(path, sizeof(path)) || !out(path) || !out("\n");
}

enum { LONG = 1, ALL = 2, SINGLE = 4, HUMAN = 8, STAT = 16 };

static bool details(const char *path, ciel_dirent_t *e, bool human)
{
    unsigned time = ciel_fs_action(CIEL_FS_MODIFIED, path, NULL);
    char bytes[21];
    unsigned n = sizeof(bytes);
    bytes[--n] = 0;
    /* Avoid a compiler-specific 64-bit division runtime on i386. */
    uint64_t size = e->size;
    unsigned unit = 0;
    const char *units[] = {" B", " KiB", " MiB", " GiB", " TiB", " PiB", " EiB"};
    while (human && size >= 1024) {
        size = (size >> 10) + ((size & 1023) >= 512);
        unit++;
    }
    do {
        unsigned rem = 0;
        uint64_t q = 0;
        for (int i = 63; i >= 0; i--) {
            rem = rem * 2 + ((size >> i) & 1);
            q = (q << 1) | (rem >= 10);
            if (rem >= 10)
                rem -= 10;
        }
        bytes[--n] = '0' + rem;
        size = q;
    } while (size);
    return out(e->type == CIEL_DIRENT_DIR ? "dir   " :
               e->type == CIEL_DIRENT_SYMLINK ? "link  " : "file  ") &&
           out(bytes + n) && out(units[unit]) && out("  ") && number(time) && out(" ms  ");
}

static int list(const char *path, unsigned flags, unsigned depth, bool tree)
{
    ciel_dirent_t e = {0};
    if (ciel_stat(path, &e) != 1)
        return error("cannot stat", path);
    if (e.type != CIEL_DIRENT_DIR || (flags & STAT))
        return ((flags & (LONG | STAT)) && !details(path, &e, flags & HUMAN)) || !out(path) || !out("\n");
    int fd = ciel_opendir(path);
    if (fd < 0)
        return error("cannot list directory", path);
    int r, failed = 0;
    unsigned col = 0;
    while ((r = ciel_readdir(fd, &e)) == 1) {
        if (!(flags & ALL) && e.name[0] == '.')
            continue;
        char child[CIEL_PATH_MAX];
        char base[CIEL_PATH_MAX];
        if (ciel_path(CIEL_PATH_CWD, path, base, sizeof(base)) ||
            ciel_path_join(base, e.name, child, sizeof(child))) {
            failed = error("path too long", path);
            break;
        }
        bool dir = e.type == CIEL_DIRENT_DIR;
        if (tree && !write_all(1, "                          ", depth * 2))
            break;
        if (((flags & LONG) && !details(child, &e, flags & HUMAN)) || !out(e.name) || (dir && !out("/")))
            break;
        if (e.type == CIEL_DIRENT_SYMLINK) {
            if ((flags & LONG) && ciel_readlink(child, base, sizeof(base)) >= 0) {
                if (!out(" -> ") || !out(base))
                    break;
            } else if (!out("@"))
                break;
        }
        if (flags & (LONG | SINGLE) || tree || ++col == 4) {
            if (!out("\n"))
                break;
            col = 0;
        } else if (!out("  "))
            break;
        if (tree && dir && list(child, flags, depth + 1, true)) {
            failed = 1;
            break;
        }
    }
    close(fd);
    return failed || r != 0 || (col && !out("\n"));
}

int cmd_ls(int argc, char **argv)
{
    unsigned flags;
    int i = options(argc, argv, "la1h", &flags);
    if (i < 0)
        return 2;
    if (i == argc)
        return list(".", flags, 0, false);
    int failed = 0;
    bool many = argc - i > 1;
    for (; i < argc; i++) {
        if (many && (!out(argv[i]) || !out(":\n")))
            return 1;
        failed |= list(argv[i], flags, 0, false);
    }
    return failed;
}

int cmd_stat(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    int failed = 0;
    for (int i = 1; i < argc; i++)
        failed |= list(argv[i], STAT, 0, false);
    return failed;
}

int cmd_tree(int argc, char **argv)
{
    return argc > 2 ? 2 : list(argc == 2 ? argv[1] : ".", ALL, 0, true);
}

static int transfer(int argc, char **argv, bool copy)
{
    unsigned flags = 0;
    int i = options(argc, argv, copy ? "rRf" : "f", &flags);
    if (i < 0 || argc - i < 2)
        return 2;
    const char *dest = argv[argc - 1];
    struct stat entry;
    if (argc - i > 2 && (stat(dest, &entry) || !S_ISDIR(entry.st_mode)))
        return error("expected directory", dest);
    int failed = 0;
    for (; i < argc - 1; i++) {
        char target[CIEL_PATH_MAX];
        if (copy && !(flags & 3) && !stat(argv[i], &entry) &&
            S_ISDIR(entry.st_mode) && readlink(argv[i], target, sizeof(target)) < 0)
            failed = error("cp: directory requires -r", argv[i]);
        else if (ciel_fs_action(copy ? CIEL_FS_COPY : CIEL_FS_MOVE, argv[i], dest))
            failed = error(argv[0], argv[i]);
    }
    return failed;
}

int cmd_cp(int argc, char **argv) { return transfer(argc, argv, true); }
int cmd_mv(int argc, char **argv) { return transfer(argc, argv, false); }

int cmd_ln(int argc, char **argv)
{
    if (argc != 4 || strcmp(argv[1], "-s"))
        return 2;
    return symlink(argv[2], argv[3]) ? error("ln", strerror(errno)) : 0;
}

int cmd_readlink(int argc, char **argv)
{
    char target[CIEL_PATH_MAX];
    if (argc != 2)
        return 2;
    ssize_t n = readlink(argv[1], target, sizeof(target));
    return n < 0 ? error("readlink", strerror(errno)) : !write_all(1, target, n) || !out("\n");
}

int cmd_rm(int argc, char **argv)
{
    unsigned flags;
    int i = options(argc, argv, "rRf", &flags);
    if (i < 0 || (i == argc && !(flags & 4)))
        return 2;
    char cwd[CIEL_PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd)))
        return error("rm", "cannot determine current directory");
    int failed = 0;
    for (; i < argc; i++) {
        char path[CIEL_PATH_MAX];
        if (ciel_path(CIEL_PATH_CWD, argv[i], path, sizeof(path))) {
            failed = error("rm", argv[i]);
            continue;
        }
        struct stat e;
        char target[CIEL_PATH_MAX];
        size_t n = strlen(path);
        if (!strncmp(cwd, path, n) && (!cwd[n] || cwd[n] == '/'))
            failed = error("rm", "cannot remove current directory or its ancestor");
        else if (!(flags & 3) && !stat(path, &e) && S_ISDIR(e.st_mode) &&
                 readlink(path, target, sizeof(target)) < 0)
            failed = error("rm: directory requires -r", path);
        else if (flags & 3) {
            int r = ciel_fs_action(CIEL_FS_REMOVE_TREE, path, NULL);
            if (r && !((flags & 4) && r == CIEL_ERR_NOT_FOUND))
                failed = error("rm", argv[i]);
        } else if (unlink(path) && !((flags & 4) && errno == ENOENT))
            failed = error("rm", argv[i]);
    }
    return failed;
}

int cmd_mkdir(int argc, char **argv)
{
    unsigned parents;
    int i = options(argc, argv, "p", &parents);
    if (i < 0 || i == argc)
        return 2;
    int failed = 0;
    for (; i < argc; i++)
        if (parents ? ciel_fs_action(CIEL_FS_MKDIRS, argv[i], NULL) : mkdir(argv[i], 0777))
            failed = error("mkdir", argv[i]);
    return failed;
}

int cmd_touch(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    int failed = 0;
    for (int i = 1; i < argc; i++)
        if (ciel_fs_action(CIEL_FS_TOUCH, argv[i], NULL))
            failed = error("touch", argv[i]);
    return failed;
}

int cmd_mount(int argc, char **argv)
{
    (void)argv;
    return argc != 1 ? 2 : list("/volumes", ALL | SINGLE, 0, false);
}

int cmd_sync(int argc, char **argv)
{
    (void)argv;
    if (argc != 1)
        return 2;
    return ciel_sync() ? error("sync", "write failed") : 0;
}
