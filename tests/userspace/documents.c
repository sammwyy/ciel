#include <ciel/api.h>
#include <ciel/string.h>

static int matches(unsigned kind, const char *name, const char *expected)
{
    char path[CIEL_PATH_MAX], data[32];
    if (ciel_path(kind, name, path, sizeof(path)))
        return 0;
    int fd = ciel_open(path);
    int n = ciel_read(fd, data, sizeof(data));
    return !ciel_close(fd) && n == (int)strlen(expected) && !memcmp(data, expected, n);
}

static int dated_listing(void)
{
    int fd = ciel_opendir("/apps/image_viewer.app/assets");
    ciel_dirent_t entry;
    uint32_t date;
    /* An invalid output must not advance the directory cursor. */
    if (fd < 0 || ciel_readdir_dated(fd, &entry, NULL) >= 0)
        return 0;
    int found = 0;
    while (ciel_readdir_dated(fd, &entry, &date) == 1)
        if (!strcmp(entry.name, "demo.bmp") && date >= 19000101 && entry.size)
            found = 1;
    return !ciel_close(fd) && found;
}

/* Exercise both sides of the editor's editable size boundary. */
int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "unicode")) {
        const char sample[] = "uno uno\r\n\xc3\xb1\xc3\xbc\r\n";
        return ciel_replace_file("/tmp/unicode.txt", -1, sample, sizeof(sample)-1) ? 1 : 0;
    }
    if (argc > 1 && !strcmp(argv[1], "verify-unicode"))
        return matches(CIEL_PATH_TEMP, "unicode.txt", "double double\r\n\xc3\xbc\r\nx\r\n") ? 74 : 1;
    if (argc > 1 && !strcmp(argv[1], "picker"))
        return matches(CIEL_PATH_DOCUMENTS, "first.txt", "one two three") &&
               matches(CIEL_PATH_TEMP, "original.txt", "external\n") &&
               matches(CIEL_PATH_TEMP, "result.md", "xyzwalpha\n") &&
               matches(CIEL_PATH_TEMP, "replaced.txt", "xyzalpha\n") ? 72 : 10;
    if (argc > 1 && !strcmp(argv[1], "short-bmp")) {
        /* Valid header and one scanline: a failed decode has already
         * written pixels by the time the next row hits EOF. */
        char row[54 + 128 * 3];
        int fd = ciel_open("/apps/image_viewer.app/assets/demo.bmp");
        if (fd < 0 || ciel_read(fd, row, sizeof(row)) != sizeof(row) || ciel_close(fd))
            return 11;
        return ciel_replace_file("/tmp/short.bmp", -1, row, sizeof(row)) ? 12 : 73;
    }
    if (argc > 1 && !strcmp(argv[1], "files")) {
        ciel_dirent_t info;
        return matches(CIEL_PATH_HOME, "entry.ini", "alpha\n") &&
               matches(CIEL_PATH_HOME, "second.txt", "beta\n") &&
               matches(CIEL_PATH_DOCUMENTS, "renamed.ini", "alpha\n") &&
               matches(CIEL_PATH_DOCUMENTS, "second.txt", "beta\n") &&
               ciel_stat("/tmp/renamed.ini", &info) == CIEL_ERR_NOT_FOUND ? 71 : 9;
    }
    if (argc > 1 && !strcmp(argv[1], "conflict"))
        return matches(CIEL_PATH_HOME, "0-change.txt", "external\n") &&
               matches(CIEL_PATH_DOCUMENTS, "copy.txt", "xoriginal\n") ? 69 : 7;
    int create = argc > 1 && !strcmp(argv[1], "create");
    if (create && !dated_listing())
        return 8;
    char block[1024];
    for (int large = 0; large < 2; large++) {
        const char *path = large ? "/tmp/view.txt" : "/tmp/edit.txt";
        int fd = ciel_open_flags(path, create ? CIEL_O_CREAT | CIEL_O_WRONLY : CIEL_O_RDONLY);
        if (fd < 0)
            return 1;
        if (!create && !large && (ciel_read(fd, block, 1) != 1 || block[0] != 'x'))
            return 2;
        for (unsigned i = 0; i < (large ? 257u : 8u); i++) {
            if (create) {
                memset(block, 'a' + i % 26, sizeof(block));
                if (ciel_write(fd, block, sizeof(block)) != sizeof(block))
                    return 3;
            } else {
                if (ciel_read(fd, block, sizeof(block)) != sizeof(block))
                    return 4;
                for (unsigned j = 0; j < sizeof(block); j++)
                    if (block[j] != (char)('a' + i % 26))
                        return 5;
            }
        }
        if (!create && ciel_read(fd, block, 1) != 0)
            return 6;
        ciel_close(fd);
        if (!create)
            ciel_unlink(path);
    }
    return 0;
}
