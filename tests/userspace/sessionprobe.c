#include <ciel/api.h>
#include <ciel/string.h>

static int exact(const char *path, const char *expected)
{
    int fd = ciel_open(path);
    char buf[128];
    int n = ciel_read(fd, buf, sizeof(buf));
    return ciel_close(fd) || n != (int)strlen(expected) || memcmp(buf, expected, n);
}

static int wait_sources(void)
{
    int pipe[2], status;
    char data[16];
    if (ciel_pipe(pipe))
        return 1;
    ciel_wait_item_t items[] = {
        { CIEL_WAIT_FD, pipe[0], CIEL_READABLE, 0 },
        { CIEL_WAIT_FD, pipe[1], CIEL_WRITABLE, 0 },
    };
    if (ciel_wait_many(items, 2, 0) != 1 || items[0].ready ||
        items[1].ready != CIEL_WRITABLE ||
        ciel_wait_many((void *)0x100000, 1, 0) != CIEL_ERR_INVALID ||
        ciel_wait_many(items, CIEL_WAIT_MAX + 1, 0) != CIEL_ERR_INVALID)
        return 2;
    ciel_system_info_t before, after;
    items[1] = (ciel_wait_item_t){ CIEL_WAIT_TIMER, 18, CIEL_EXPIRED, 0 };
    if (ciel_sysinfo(&before) || ciel_wait_many(items, 1, 4) != 0 || items[0].ready)
        return 3;
    if (ciel_wait_many(items, 2, 1000) != 1 ||
        items[1].ready != CIEL_EXPIRED || ciel_sysinfo(&after) ||
        after.uptime_ms - before.uptime_ms < 22)
        return 8;
    const char *args[] = {"echo", "ready"};
    ciel_spawn_io_t io = {{-1, pipe[1], 2}, -1};
    int pid = ciel_spawn_io("echo", 2, args, &io);
    if (pid < 1 || ciel_close(pipe[1]))
        return 4;
    items[1] = (ciel_wait_item_t){ CIEL_WAIT_PROCESS, pid, CIEL_EXITED, 0 };
    if (ciel_wait_many(items, 2, 3000) < 1 || !(items[0].ready & CIEL_READABLE) ||
        ciel_wait_many(items + 1, 1, 3000) != 1 || items[1].ready != CIEL_EXITED ||
        ciel_wait_many(items, 2, 0) != 2 || !(items[0].ready & CIEL_HANGUP) ||
        ciel_read(pipe[0], data, sizeof(data)) != 6 || memcmp(data, "ready\n", 6) ||
        ciel_read(pipe[0], data, 1) || ciel_wait(pid, &status) != pid || status ||
        ciel_wait_many(items + 1, 1, 0) != CIEL_ERR_NOT_FOUND || ciel_close(pipe[0]) ||
        ciel_wait_many(items, 1, 0) != CIEL_ERR_BAD_DESCRIPTOR)
        return 5;
    if (ciel_pty(pipe))
        return 6;
    items[0].handle = pipe[1];
    if (ciel_write(pipe[0], "x", 1) != 1 || ciel_wait_many(items, 1, 0) ||
        ciel_write(pipe[0], "\n", 1) != 1 || ciel_wait_many(items, 1, 0) != 1 ||
        ciel_read(pipe[1], data, 2) != 2 || memcmp(data, "x\n", 2) ||
        ciel_close(pipe[0]) || ciel_close(pipe[1]))
        return 7;
    return 0;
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

static int channels(const char *endpoint)
{
    const char *requests[] = {"GET /first HTTP/1.0\r\n\r\n", "GET /second HTTP/1.0\r\n\r\n"};
    for (unsigned i = 0; i < 2; i++) {
        unsigned n = strlen(requests[i]);
        if (ciel_tcp_dial(i, endpoint) || ciel_tcp_write(i, requests[i], n) != (int)n)
            return 1;
    }
    for (int i = 1; i >= 0; i--) {
        char data[CIEL_NET_BLOCK * 2 + 1];
        int n;
        unsigned used = 0;
        while (used <= CIEL_NET_BLOCK && (n = ciel_tcp_read(i, data + used)) > 0)
            used += n;
        data[used] = 0;
        if (used > CIEL_NET_BLOCK || n || !strstr(data, i ? "\r\n\r\nsecond" : "\r\n\r\nfirst") ||
            ciel_tcp_close(i))
            return 2;
    }
    return 75;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "channels"))
        return channels(argv[2]);
    if (argc == 2 && (!strcmp(argv[1], "https") || !strcmp(argv[1], "https6") || !strcmp(argv[1], "http6"))) {
        static const char pattern[] = "verified stream\n";
        const char *single = !strcmp(argv[1], "http6") ? "/tmp/http6" : argv[1][5] ? "/tmp/out6" : NULL;
        char block[512];
        for (unsigned i = 0; i < (single ? 1u : 2u); i++) {
            int fd = ciel_open(single ? single : i ? "/tmp/copy" : "/tmp/out");
            unsigned total = 0;
            int n;
            while ((n = ciel_read(fd, block, sizeof(block))) > 0)
                for (int j = 0; j < n; j++)
                    if (block[j] != pattern[total++ % (sizeof(pattern) - 1)])
                        return 15;
            if (n || total != 2000 * (sizeof(pattern) - 1) || ciel_close(fd))
                return 16;
        }
        return 66;
    }
    if (argc == 2 && !strcmp(argv[1], "http")) {
        char block[1024];
        int fd = ciel_open("/tmp/data"), n;
        unsigned total = 0;
        if (fd < 0 || exact("/tmp/chunks", "One\nTwo\n") || ciel_open("/tmp/short") >= 0)
            return 11;
        while ((n = ciel_read(fd, block, sizeof(block))) > 0)
            for (int i = 0; i < n; i++)
                if ((unsigned char)block[i] != (total++ & 255))
                    return 12;
        return !n && total == 1281 * 256 && !ciel_close(fd) ? 65 : 13;
    }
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
    if (exact("/tmp/longflags", "2:CAT3\n") || exact("/tmp/braced", "inherited_value\n"))
        return 54;
    char usage[64], synopsis[64];
    int a = ciel_open("/tmp/usage"), b = ciel_open("/tmp/synopsis");
    int len = ciel_read(b, synopsis, sizeof(synopsis));
    if (len < 12 || ciel_read(a, usage, len) != len ||
        memcmp(usage, synopsis, len) || memcmp(usage, "Usage: grep ", 12) ||
        ciel_close(a) || ciel_close(b))
        return 55;
    const char *network[] = {"ping", "ifconfig", "nslookup", "httpget", "dhcp", "curl", "wget"};
    for (unsigned i = 0; i < sizeof(network) / sizeof(*network); i++)
        if (ciel_command_resolve(network[i], path, sizeof(path)) ||
            strcmp(path, "/system/bin/netutils.elf"))
            return 52;
    ciel_dirent_t err;
    if (ciel_stat("/tmp/errors", &err) != 1 || !err.size)
        return 53;
    int r = wait_sources();
    if (r)
        return 70 + r;
    r = descriptors();
    return r ? 40 + r : 60;
}
