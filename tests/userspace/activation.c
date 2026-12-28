#include <ciel/api.h>
#include <ciel/string.h>
#include <stdbool.h>

static const char id[] = "test.receiver";
static const char first[] = "/tmp/first note.MD";
static const char second[] = "/tmp/hello ; $world.md";

static int write_icon(uint8_t red)
{
    uint8_t bmp[58] = {
        'B', 'M', [2] = 58, [10] = 54, [14] = 40, [18] = 1, [22] = 1,
        [26] = 1, [28] = 24, [54] = 0x33, 0x22, red
    };
    int fd = ciel_open_flags("tile.bmp", CIEL_O_CREAT | CIEL_O_WRONLY | CIEL_O_TRUNC);
    return fd < 0 || ciel_write(fd, bmp, sizeof(bmp)) != sizeof(bmp) || ciel_close(fd);
}

static int check_icon(uint32_t color)
{
    uint32_t pixels[16 * 16];
    if (ciel_icon("@test.receiver", 16, pixels))
        return 0;
    for (unsigned i = 0; i < 16 * 16; i++)
        if (pixels[i] != color)
            return 0;
    return 1;
}

static int receiver(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], first) || !check_icon(0xff662233))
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

static int check_transparency(void)
{
    uint32_t pixels[16*16];
    if (ciel_icon("@org.ciel.snake", 16, pixels))
        return 0;
    bool clear = false, solid = false, edge = false;
    for (unsigned i = 0; i < 16*16; i++) {
        unsigned a = pixels[i] >> 24;
        clear |= a == 0;
        solid |= a == 255;
        edge |= a != 0 && a != 255;
    }
    return clear && solid && edge;
}

static int create(const char *path, const char *data)
{
    int fd = ciel_open_flags(path, CIEL_O_WRONLY | CIEL_O_CREAT);
    int n = strlen(data);
    return fd < 0 || ciel_write(fd, data, n) != n || ciel_close(fd);
}

static int check_failures(void)
{
    char root[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_APPS, NULL, root, sizeof(root)) ||
        ciel_chdir(root) || ciel_mkdir("missing.app") || ciel_mkdir("future.app") ||
        ciel_copy("/tests/chainprobe.elf", "missing.app/main.elf") ||
        ciel_copy("/tests/activation.elf", "future.app/main.elf") ||
        create("missing.app/manifest", "[app]\nid=test.missing\nname=Missing\nversion=1\n"
               "[desktop]\nexec=main.elf\n[files]\nextensions=md\n") ||
        create("future.app/manifest", "[app]\nid=test.future\nname=Future\nversion=1\n"
               "[desktop]\nexec=main.elf\n[requires]\nsystem=10.0\n") ||
        ciel_app_refresh())
        return 6;
    if (ciel_app_launch("test.future", NULL) != CIEL_APP_VERSION)
        return 7;
    int result = ciel_open_with(first, "test.missing");
    if (result != CIEL_APP_DEPENDENCY ||
        strcmp(ciel_launch_message(result), "Missing: libcielchain.so"))
        return 8;
    return 0;
}

int main(int argc, char **argv)
{
    char path[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_APP_ID, NULL, path, sizeof(path)))
        return receiver(argc, argv);
    if (!check_transparency())
        return 14;
    if (ciel_path(CIEL_PATH_USER_APPS, "receiver.app", path, sizeof(path)) ||
        ciel_mkdir(path) || ciel_chdir(path) ||
        ciel_copy("/tests/activation.elf", "main.elf") || write_icon(0x11) ||
        create("manifest", "[app]\nid=test.receiver\nname=Receiver\nversion=1\n"
               "[desktop]\nexec=main.elf\nicon=tile.bmp\nsingle_instance=true\n[files]\nextensions=md\n") ||
        ciel_app_refresh() || !check_icon(0xff112233) ||
        write_icon(0x66) || !check_icon(0xff662233) ||
        ciel_chdir("/tmp") || create(first, "a") || create(second, "b"))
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
        ciel_app_launch("org.ciel.about", first) != CIEL_APP_REFUSED ||
        ciel_kill(pid) || ciel_wait(pid, NULL) != pid)
        return 4;
    int again = ciel_app_launch("org.ciel.about", NULL);
    if (again <= 0 || again == pid || ciel_kill(again) || ciel_wait(again, NULL) != again)
        return 13;
    int a = ciel_launch_default("terminal", NULL);
    int b = ciel_app_launch("org.ciel.terminal", NULL);
    if (a <= 0 || b <= 0 || a == b || ciel_kill(a) || ciel_kill(b) ||
        ciel_wait(a, NULL) != a || ciel_wait(b, NULL) != b)
        return 5;
    int error = check_failures();
    return error ? error : 29; /* Parent only, after collecting the receiver. */
}
