#include <ciel/api.h>
#include <ciel/string.h>

static int exact(const char *path, const char *expected)
{
    int fd = ciel_open(path);
    char buf[128];
    int n = ciel_read(fd, buf, sizeof(buf));
    return ciel_close(fd) || n != (int)strlen(expected) || memcmp(buf, expected, n);
}

static int descriptors(void)
{
    int data[2], status;
    if (ciel_pipe(data))
        return 1;
    int writer = ciel_dup(data[1], -1);
    const char bytes[] = {0, 3, (char)255, '\n', 0};
    char buf[8];
    if (writer < 3 || ciel_close(data[1]) || ciel_write(writer, bytes, 5) != 5 ||
        ciel_close(writer) || ciel_read(data[0], buf, sizeof(buf)) != 5 ||
        memcmp(buf, bytes, 5) || ciel_read(data[0], buf, 1) || ciel_close(data[0]))
        return 2;
    int fd = ciel_open("/tmp/result");
    int copy = ciel_dup(fd, -1);
    if (copy < 3 || ciel_read(copy, buf, 2) != 2 || ciel_read(fd, buf + 2, 3) != 3 ||
        memcmp(buf, "hello", 5) || ciel_close(copy) || ciel_close(fd))
        return 3;
    const char *args[] = {"echo", "dispatch"};
    if (ciel_pipe(data))
        return 4;
    ciel_spawn_io_t io = {{-1, data[1], 2}, -1};
    int pid = ciel_spawn_io("echo", 2, args, &io);
    if (pid < 1 || ciel_close(data[1]) || ciel_wait(pid, &status) != pid || status ||
        ciel_read(data[0], buf, 8) != 8 || memcmp(buf, "dispatch", 8) ||
        ciel_read(data[0], buf, 8) != 1 || ciel_read(data[0], buf, 8) || ciel_close(data[0]))
        return 5;
    if (ciel_pipe(data) || ciel_close(data[0]) ||
        ciel_write(data[1], bytes, 5) != CIEL_BROKEN_PIPE || ciel_close(data[1]))
        return 6;

    fd = ciel_open("/tmp/result");
    const char *child[] = {"sessionprobe", "read"};
    io = (ciel_spawn_io_t){{fd, 1, 2}, -1};
    pid = ciel_spawn_io("/tests/sessionprobe.elf", 2, child, &io);
    if (pid < 1 || ciel_wait(pid, &status) != pid || status ||
        ciel_read(fd, buf, 6) != 6 || memcmp(buf, " world", 6) || ciel_close(fd))
        return 7;

    int size = (17 << 16) | 54;
    if (ciel_pty(data) || ciel_tty(data[0], CIEL_TTY_RESIZE, size) ||
        ciel_tty(data[1], CIEL_TTY_SIZE, 0) != size ||
        ciel_write(data[0], "ab\bX\n", 5) != 5 || ciel_read(data[1], buf, 8) != 3 ||
        memcmp(buf, "aX\n", 3) || ciel_read(data[0], buf, 8) != 5 ||
        ciel_tty(data[1], CIEL_TTY_RAW, 0) || ciel_write(data[0], bytes, 5) != 5 ||
        ciel_read(data[1], buf, 8) != 5 || memcmp(buf, bytes, 5) ||
        ciel_read(data[0], buf, 8) != CIEL_AGAIN ||
        ciel_close(data[0]) || ciel_read(data[1], buf, 8) || ciel_close(data[1]))
        return 8;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "read")) {
        char buf[5];
        return ciel_read(0, buf, sizeof(buf)) != 5 || memcmp(buf, "hello", 5) ||
               ciel_read(3, buf, 1) != CIEL_ERR_BAD_DESCRIPTOR;
    }
    if (argc == 2 && !strcmp(argv[1], "large"))
        return exact("/tmp/early", "error\nerror\nerror\n") ||
               exact("/tmp/all", "    2560\n") ? 61 : 62;
    if (argc == 2 && !strcmp(argv[1], "second"))
        return exact("/tmp/first", "/tmp\n") || exact("/tmp/second", "/shared\n") ? 63 : 64;
    if (exact("/tmp/result", "hello world\nhello again\n") ||
        exact("/tmp/case", "2:CAT3\n") || exact("/tmp/out", "yes\n") ||
        exact("/tmp/foreign", "ring3: stream complete\n") ||
        exact("/tmp/which", "/system/bin/corebox.elf\n") ||
        exact("/tmp/env", "inherited\n") || exact("/tmp/ordered", "1\n2\n") ||
        exact("/tmp/empty", "") || exact("/tmp/status", "1\n"))
        return 51;
    char path[CIEL_PATH_MAX];
    const char *network[] = {"ping", "ifconfig", "nslookup", "httpget"};
    for (unsigned i = 0; i < 4; i++)
        if (ciel_command_resolve(network[i], path, sizeof(path)) ||
            strcmp(path, "/system/bin/netutils.elf"))
            return 52;
    ciel_dirent_t err;
    if (ciel_stat("/tmp/errors", &err) != 1 || !err.size)
        return 53;
    int r = descriptors();
    return r ? 40 + r : 60;
}
