#include <ciel/api.h>
#include <ciel/string.h>

int main(int argc, char **argv)
{
    const char *path = "/tmp/live-watch";
    if (argc == 2 && !strcmp(argv[1], "writer")) {
        /* Let the parent park before the mutation. */
        if (ciel_wait_many(NULL, 0, 30))
            return 11;
        return ciel_mkdir(path) ? 12 : 0;
    }
    int fd = ciel_watch("/tmp");
    int alias = ciel_dup(fd, -1);
    if (fd < 3 || alias < 3 || ciel_close(fd) ||
        ciel_watch("/system/docs/help.txt") != CIEL_ERR_NOT_DIRECTORY)
        return 1;
    ciel_wait_item_t item = { CIEL_WAIT_FD, alias, CIEL_READABLE, 0 };
    if (ciel_wait_many(&item, 1, 0) != 0)
        return 2;
    const char *args[] = {"/tests/watchprobe.elf", "writer"};
    int child = ciel_spawn(args[0], 2, args);
    if (child < 1 || ciel_wait_many(&item, 1, 1500) != 1 || item.ready != CIEL_READABLE)
        return 3;
    ciel_file_event_t event;
    if (ciel_read(alias, &event, sizeof(event)) != sizeof(event) ||
        event.type != CIEL_WATCH_CREATE || strcmp(event.name, "live-watch") ||
        ciel_wait_many(&item, 1, 0) != 0)
        return 4;
    int status;
    if (ciel_wait(child, &status) != child || status || ciel_close(alias))
        return 5;
    item.handle = ciel_watch(path);
    if (item.handle < 3 || ciel_unlink(path) || ciel_wait_many(&item, 1, 0) != 1 ||
        !(item.ready & CIEL_HANGUP) || ciel_read(item.handle, &event, sizeof(event)) ||
        ciel_close(item.handle))
        return 6;
    if (ciel_file_current(path, -1) != 1 || ciel_replace_file(path, -1, "1", 1))
        return 7;
    int original = ciel_open(path), writer = ciel_open(path);
    if (original < 0 || writer < 0 || ciel_file_current(path, original) != 1 ||
        ciel_replace_file(path, writer, "2", 1) || ciel_file_current(path, writer) != 1 ||
        ciel_file_current(path, original) || ciel_file_current(path, -1))
        return 8;
    if (ciel_unlink(path) || ciel_replace_file(path, -1, "2", 1) ||
        ciel_file_current(path, writer) || ciel_close(original) || ciel_close(writer) ||
        ciel_unlink(path))
        return 9;
    return 68;
}
