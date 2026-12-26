/* Install two personal providers, then keep one library mapped while the
 * other process loads a different file under the very same basename. */
#include <ciel/api.h>
#include <ciel/string.h>

static int install(const char *name, const char *manifest, const char *lib)
{
    char root[CIEL_PATH_MAX], path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_APPS, name, root, sizeof(root)) ||
        ciel_mkdir(root) ||
        ciel_path_join(root, "bin", path, sizeof(path)) || ciel_mkdir(path) ||
        ciel_path_join(root, "bin/tool.elf", path, sizeof(path)) ||
        ciel_copy("/tests/bundleprobe.elf", path) ||
        ciel_path_join(root, "lib", path, sizeof(path)) || ciel_mkdir(path) ||
        ciel_path_join(root, "lib/libprivate.so", path, sizeof(path)) ||
        ciel_copy(lib, path) ||
        ciel_path_join(root, "lib/libcielbmp.so.1", path, sizeof(path)) ||
        ciel_copy(lib, path) ||
        ciel_path_join(root, "manifest", path, sizeof(path)))
        return -1;
    int fd = ciel_open_flags(path, CIEL_O_WRONLY | CIEL_O_CREAT);
    int length = strlen(manifest);
    return fd < 0 || ciel_write(fd, manifest, length) != length || ciel_close(fd);
}

int main(int argc, char **argv)
{
    char id[CIEL_NAME_MAX], path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_APP_ID, 0, id, sizeof(id)) < 0) {
        if (argc != 1 || !strcmp(argv[0], "forged"))
            return 1;
        return install("red.app", "[app]\nid=test.first\nname=Red\nversion=1\n"
                       "[commands]\nalpha=bin/tool.elf\n", "/tests/lib/red/libprivate.so") ||
               install("blue.app", "[app]\nid=test.second\nname=Blue\nversion=1\n"
                       "[commands]\nbeta=bin/tool.elf\n", "/tests/lib/blue/libprivate.so") ||
               ciel_app_refresh();
    }
    int handle = ciel_dlopen("libprivate.so");
    int bmp = ciel_dlopen("libcielbmp.so.1");
    if (handle <= 0 || !ciel_dlsym(bmp, "ciel_bmp_decode") ||
        ciel_path(CIEL_APP_BUNDLE, "../outside", path, sizeof(path)) != -1 ||
        ciel_path(CIEL_APP_DATA, "result", path, sizeof(path)))
        return 2;
    int fd = ciel_open_flags(path, CIEL_O_WRONLY | CIEL_O_CREAT);
    if (fd < 0 || ciel_write(fd, id, strlen(id)) != (int)strlen(id) || ciel_close(fd))
        return 3;
    if (!strcmp(id, "test.second")) {
        unsigned (*next)(void) = ciel_dlsym(handle, "ciel_tls_next");
        return strcmp(argv[0], "forged") || !next || next() != 6;
    }
    unsigned (*next)(void) = ciel_dlsym(handle, "ciel_state_next");
    if (strcmp(id, "test.first") || !next || next() != 8 ||
        ciel_command_resolve("beta", path, sizeof(path)))
        return 4;
    const char *args[] = { "forged" };
    int pid = ciel_spawn(path, 1, args), status;
    if (pid <= 0 || ciel_wait(pid, &status) != pid || status || next() != 9)
        return 5;
    char text[CIEL_NAME_MAX] = {0};
    if (ciel_path(CIEL_APP_DATA, "result", path, sizeof(path)))
        return 6;
    fd = ciel_open(path);
    if (fd < 0 || ciel_read(fd, text, sizeof(text)) != (int)strlen(id) || strcmp(text, id))
        return 7;
    return 27; /* distinguish the parent's successful exit from its child's */
}
