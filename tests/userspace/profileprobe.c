#include <ciel/api.h>
#include <ciel/string.h>

static int check(const char *path, int init)
{
    int fd = ciel_open_flags(path, init ? CIEL_O_RDWR | CIEL_O_CREAT : CIEL_O_RDONLY);
    if (fd < 0)
        return 1;
    if (init) {
        char *page = ciel_resize_arena(8192);
        if (!page)
            return 2;
        memset(page, 'a', 8192);
        if (ciel_replace_file(path, fd, page, 8192) ||
            ciel_replace_file(path, -1, "wrong", 5) != CIEL_ERR_EXISTS ||
            ciel_replace_file(path, fd, "saved", 5))
            return 2;
        ciel_resize_arena(0);
    }
    char data[5];
    int ok = !ciel_seek(fd, 0) && ciel_read(fd, data, sizeof(data)) == 5 &&
             !memcmp(data, "saved", 5);
    return ciel_close(fd) || !ok;
}

static int stream(void)
{
    const char *path = "/volumes/VOL32/STREAM.BIN";
    int fd = ciel_open(path), other = ciel_open(path);
    if (fd < 0 || other < 0)
        return 6;
    char data[1024];
    for (unsigned i = 0; i < 12 * 1024; i++) {
        if (ciel_read(fd, data, sizeof(data)) != sizeof(data) ||
            (unsigned char)data[0] != (i & 255) || data[1023] != data[0])
            return 7;
    }
    if (ciel_read(fd, data, 1) || ciel_read(other, data, 1) != 1 || data[0])
        return 8;
    return 0; /* process exit closes both descriptors */
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "stream"))
        return stream();
    int init = argc == 2 && !strcmp(argv[1], "init");
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_DOCUMENTS, "profile", path, sizeof(path)) ||
        check(path, init) || check("/data/profile", init) || check("/config/profile", init))
        return 1;
    if (init) {
        if (check("/tmp/volatile", 1) || check("/run/session", 1))
            return 2;
        /* Unmapped trailing bytes must not consume the guest's RAM when
         * launching this executable, even after the catalog is rebuilt. */
        if (ciel_command_resolve("alpha", path, sizeof(path)))
            return 6;
        int fd = ciel_open_flags(path, CIEL_O_WRONLY);
        if (fd < 0 || ciel_seek(fd, 12 << 20) != (12 << 20) ||
            ciel_write(fd, "!", 1) != 1 || ciel_close(fd))
            return 7;
    } else if (ciel_open("/tmp/volatile") >= 0 || ciel_open("/run/session") >= 0)
        return 3;
    if (ciel_command_resolve("alpha", path, sizeof(path)) ||
        ciel_command_resolve("edit", path, sizeof(path)) ||
        ciel_open_flags("/apps/write", CIEL_O_CREAT | CIEL_O_WRONLY) >= 0)
        return 4;
    ciel_handler_t pref;
    if ((init && ciel_set_default(CIEL_EXTENSION, "md", "org.ciel.editor")) ||
        ciel_preference(0, &pref) != 1 || pref.kind != CIEL_EXTENSION ||
        strcmp(pref.key, "md") || strcmp(pref.app.id, "org.ciel.editor"))
        return 9;
    return ciel_sync() ? 5 : 0;
}
