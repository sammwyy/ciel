#include <ciel/api.h>
#include <ciel/string.h>

static int count_items(void)
{
    int fd = ciel_opendir("."), count = 0, r;
    ciel_dirent_t e;
    if (fd < 0)
        return -1;
    while ((r = ciel_readdir(fd, &e)) == 1)
        count++;
    ciel_close(fd);
    return r ? -1 : count;
}

int main(int argc, char **argv)
{
    char path[CIEL_PATH_MAX], target[CIEL_PATH_MAX];
    if (argc != 2 || ciel_path(CIEL_PATH_DESKTOP, NULL, path, sizeof(path)) || ciel_chdir(path))
        return 1;
    if (!strcmp(argv[1], "empty"))
        return count_items() == 0 ? 0 : 2;
    if (!strcmp(argv[1], "create")) {
        ciel_app_info_t app;
        if (ciel_readlink("Files", target, sizeof(target)) <= 0 ||
            ciel_app_info(target, &app) || strcmp(app.id, "org.ciel.explorer") ||
            ciel_readlink("Files", target, 2) != CIEL_ERR_NAME_TOO_LONG)
            return 3;
        if (ciel_unlink("Files") || ciel_mkdir("Projects") ||
            ciel_replace_file("Note.txt", -1, "first", 5) ||
            ciel_symlink("Projects", "Folder") || ciel_symlink("Note.txt", "Note") ||
            ciel_symlink("Lost", "Broken") || ciel_symlink("A", "B") || ciel_symlink("B", "A"))
            return 4;
        int fd = ciel_open("Note");
        if (fd < 0 || ciel_replace_file("Note", fd, "saved", 5) || ciel_close(fd))
            return 5;
        if (ciel_copy("Folder", "Other") || ciel_rename("Other", "Moved") ||
            ciel_readlink("Moved", target, sizeof(target)) < 0 || strcmp(target, "Projects") ||
            ciel_unlink("Moved") || ciel_symlink("Note", "Note.txt") != CIEL_ERR_EXISTS)
            return 6;
        if (ciel_symlink("/system/docs/README.txt", "Readme") || ciel_open_flags("Readme", CIEL_O_RDWR) >= 0)
            return 7;
    }
    ciel_dirent_t e;
    if (!strcmp(argv[1], "menus"))
        return ciel_stat("sample.txt", &e) != CIEL_ERR_NOT_FOUND ||
               ciel_stat("test name.txt", &e) != 1 || e.type != CIEL_DIRENT_FILE ||
               ciel_stat("test name - Copy.txt", &e) != 1 || e.type != CIEL_DIRENT_FILE ||
               ciel_stat("another folder", &e) != 1 || e.type != CIEL_DIRENT_DIR;
    if (!strcmp(argv[1], "isolation")) {
        if (ciel_stat("Files", &e) != 1 || ciel_stat("Note.txt", &e) != CIEL_ERR_NOT_FOUND ||
            ciel_symlink("/users/alice/desktop/Note.txt", "Other") ||
            ciel_stat("Other", &e) != CIEL_ERR_ACCESS)
            return 9;
        return 0;
    }
    if (ciel_stat("Files", &e) != CIEL_ERR_NOT_FOUND || ciel_stat("A", &e) != CIEL_ERR_LOOP ||
        ciel_stat("Broken", &e) != CIEL_ERR_NOT_FOUND || ciel_stat("Folder", &e) != 1 ||
        e.type != CIEL_DIRENT_DIR || ciel_stat("Readme", &e) != 1)
        return 10;
    int fd = ciel_open("Note");
    if (fd < 0 || ciel_read(fd, target, 5) != 5 || memcmp(target, "saved", 5) || ciel_close(fd))
        return 11;
    if (!strcmp(argv[1], "clear")) {
        while (count_items() > 0) {
            fd = ciel_opendir(".");
            if (fd < 0 || ciel_readdir(fd, &e) != 1 || ciel_close(fd) || ciel_unlink(e.name))
                return 12;
        }
    }
    return 0;
}
