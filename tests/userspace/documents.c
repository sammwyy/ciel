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

/* Exercise both sides of the editor's editable size boundary. */
int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "conflict"))
        return matches(CIEL_PATH_HOME, "0-change.txt", "external\n") &&
               matches(CIEL_PATH_DOCUMENTS, "copy.txt", "xoriginal\n") ? 69 : 7;
    int create = argc > 1 && !strcmp(argv[1], "create");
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
