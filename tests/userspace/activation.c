#include <ciel/api.h>
#include <ciel/string.h>

static const char id[] = "test.receiver";
static const char first[] = "/tmp/first note.MD";
static const char second[] = "/tmp/hello ; $world.md";

static int receiver(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], first))
        return 10;
    int handle = ciel_gui_open("Receiver", 220, 140);
    ciel_gui_event_t event;
    while (ciel_gui_event(handle, &event) == 1) {
        if (event.type == CIEL_GUI_ACTIVATE) {
            char path[CIEL_PATH_MAX];
            if (ciel_activation(path, 1) != -1 || ciel_activation(path, sizeof(path)) ||
                strcmp(path, second) || ciel_activation(path, sizeof(path)) != -1)
                return 11;
            return 0;
        }
        if (event.type == CIEL_GUI_CLOSE)
            break;
    }
    return 12;
}

static int create(const char *path, const char *data)
{
    int fd = ciel_open_flags(path, CIEL_O_WRONLY | CIEL_O_CREAT);
    int n = strlen(data);
    return fd < 0 || ciel_write(fd, data, n) != n || ciel_close(fd);
}

int main(int argc, char **argv)
{
    char path[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_APP_ID, NULL, path, sizeof(path)))
        return receiver(argc, argv);
    if (ciel_path(CIEL_PATH_USER_APPS, "receiver.app", path, sizeof(path)) ||
        ciel_mkdir(path) || ciel_chdir(path) ||
        ciel_copy("/tests/activation.elf", "main.elf") ||
        create("manifest", "[app]\nid=test.receiver\nname=Receiver\nversion=1\n"
               "[desktop]\nexec=main.elf\nsingle_instance=true\n[files]\nextensions=md\n") ||
        ciel_app_refresh() || ciel_chdir("/tmp") || create(first, "a") || create(second, "b"))
        return 1;
    ciel_handler_t selected;
    int pid = ciel_open_with(first + 5, id);
    if (pid <= 0 || ciel_handler(CIEL_DOCUMENT, first, CIEL_DEFAULT_HANDLER, &selected) != 1 ||
        strcmp(selected.app.id, "org.ciel.editor") || ciel_set_default(CIEL_EXTENSION, "md", id) ||
        ciel_open_file(second + 5) != CIEL_APP_ACTIVATED || ciel_wait(0, NULL) != -1)
        return 2;
    int status;
    if (ciel_wait(pid, &status) != pid || status || ciel_set_default(CIEL_EXTENSION, "md", NULL))
        return 3;
    pid = ciel_app_launch("org.ciel.about", NULL);
    if (pid <= 0 || ciel_app_launch("org.ciel.about", NULL) != CIEL_APP_ACTIVATED ||
        ciel_app_launch("org.ciel.about", first) != CIEL_APP_UNSUPPORTED ||
        ciel_kill(pid) || ciel_wait(pid, NULL) != pid)
        return 4;
    int a = ciel_launch_default("terminal", NULL);
    int b = ciel_app_launch("org.ciel.terminal", NULL);
    if (a <= 0 || b <= 0 || a == b || ciel_kill(a) || ciel_kill(b) ||
        ciel_wait(a, NULL) != a || ciel_wait(b, NULL) != b)
        return 5;
    return 29; /* Parent only, after collecting the receiver. */
}
