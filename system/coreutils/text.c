#include <ciel/regex.h>
#include <fcntl.h>
#include "box.h"

typedef struct {
    char **paths;
    int left, fd, pos, end;
    char buf[1024];
} input_t;

/* Concatenate operands without a second copy. -1 is EOF, -2 is an error. */
static int next(input_t *in)
{
    while (in->pos == in->end) {
        if (in->fd < 0) {
            if (!in->left)
                return -1;
            const char *path = *in->paths++;
            in->left--;
            in->fd = eq(path, "-") ? STDIN_FILENO : open(path, O_RDONLY);
            if (in->fd < 0) {
                error("cannot open", path);
                return -2;
            }
        }
        int n = read(in->fd, in->buf, sizeof(in->buf));
        if (n < 0) {
            error("input", "read failed");
            return -2;
        }
        if (!n) {
            if (in->fd)
                close(in->fd);
            in->fd = -1;
        }
        in->pos = 0;
        in->end = n;
    }
    return (unsigned char)in->buf[in->pos++];
}

static input_t input(int count, char **paths)
{
    return (input_t){ .paths = paths, .left = count, .fd = count ? -1 : 0 };
}

int cmd_wc(int argc, char **argv)
{
    unsigned flags;
    int i = options(argc, argv, "lwc", &flags);
    if (i < 0)
        return 2;
    input_t in = input(argc - i, argv + i);
    unsigned totals[3] = {0};
    bool word = false, extra = false;
    int c;
    while ((c = next(&in)) >= 0) {
        bool blank = c == ' ' || c == '\t' || c == '\n' || c == '\r';
        totals[0] += c == '\n';
        totals[1] += !word && !blank;
        if (!++totals[2])
            return error("wc", "byte count overflow");
        extra = c != '\n';
        word = !blank;
    }
    if (c == -2)
        return 1;
    totals[0] += extra;
    for (i = 0; i < 3; i++)
        if (!flags || (flags & (1u << i))) {
            char digits[11];
            ciel_u32(digits, totals[i]);
            unsigned len = strlen(digits);
            if (!write_all(1, "        ", len < 8 ? 8 - len : 1) || !out(digits))
                return 1;
        }
    return !out("\n");
}

static int lines(int argc, char **argv, int *count)
{
    *count = 10;
    if (argc == 1 || *argv[1] != '-' || !argv[1][1])
        return 1;
    const char *s = argv[1];
    if (eq(s, "--"))
        return 2;
    int next = 2;
    if (eq(s, "-n") || eq(s, "--lines"))
        s = argc > 2 ? argv[next++] : NULL;
    else if (!strncmp(s, "-n", 2))
        s += 2;
    else if (!strncmp(s, "--lines=", 8))
        s += 8;
    else
        s++;
    if ((*count = decimal(s)) < 0)
        return -1;
    return next < argc && eq(argv[next], "--") ? next + 1 : next;
}

int cmd_head(int argc, char **argv)
{
    int count, first = lines(argc, argv, &count);
    if (first < 0)
        return 2;
    input_t in = input(argc - first, argv + first);
    char buf[1024];
    unsigned n = 0;
    int c = -1;
    while (count && (c = next(&in)) >= 0) {
        buf[n++] = c;
        if (c == '\n')
            count--;
        if (n == sizeof(buf)) {
            if (!write_all(1, buf, n))
                return 1;
            n = 0;
        }
    }
    return c == -2 || !write_all(1, buf, n);
}

int cmd_grep(int argc, char **argv)
{
    unsigned flags, matches = 0;
    int first = options(argc, argv, "invc", &flags);
    if (first < 0 || first == argc)
        return 2;
    const char *pattern = argv[first++];
    if (strlen(pattern) > 192)
        return error("grep", "pattern exceeds 192 bytes");
    for (int i = first; i == first || i < argc; i++) {
        input_t in = input(i < argc, argv + i);
        char line[4097];
        unsigned n = 0, row = 0;
        for (;;) {
            int c = next(&in);
            if (c == -2)
                return 1;
            if (c < 0 && !n)
                break;
            if (c >= 0 && c != '\n') {
                if (n == sizeof(line) - 1 || !c)
                    return error("grep", "expected text lines up to 4096 bytes");
                line[n++] = c;
                continue;
            }
            line[n] = 0;
            n = 0;
            row++;
            if (regex_match(pattern, line, flags & 1) == !!(flags & 4))
                continue;
            matches++;
            if (flags & 8)
                continue;
            if ((argc - first > 1 && (!out(argv[i]) || !out(":"))) ||
                ((flags & 2) && (!number(row) || !out(":"))) || !out(line) || !out("\n"))
                return 1;
        }
    }
    if ((flags & 8) && (!number(matches) || !out("\n")))
        return 1;
    return !matches;
}

/* Retain only the requested suffix. Never discard part of a retained line. */
int cmd_tail(int argc, char **argv)
{
    int count, first = lines(argc, argv, &count);
    if (first < 0)
        return 2;
    if (!count)
        return 0;
    input_t in = input(argc - first, argv + first);
    char ring[16384];
    unsigned start = 0, length = 0;
    int rows = 0, c;
    while ((c = next(&in)) >= 0) {
        if (rows == count) {
            while (length) {
                length--;
                char drop = ring[start];
                start = (start + 1) % sizeof(ring);
                if (drop == '\n')
                    break;
            }
            rows--;
        }
        if (length == sizeof(ring))
            return error("tail", "retained lines exceed 16 KiB");
        ring[(start + length++) % sizeof(ring)] = c;
        rows += c == '\n';
    }
    unsigned part = length < sizeof(ring) - start ? length : sizeof(ring) - start;
    return c == -2 || !write_all(1, ring + start, part) || !write_all(1, ring, length - part);
}

int cmd_sort(int argc, char **argv)
{
    unsigned reverse;
    int first = options(argc, argv, "r", &reverse);
    if (first < 0)
        return 2;
    input_t in = input(argc - first, argv + first);
    char data[16384], *rows[1024];
    unsigned n = 0, start = 0, count = 0;
    for (;;) {
        int c = next(&in);
        if (c == -2)
            return 1;
        if (c < 0 && n == start)
            break;
        if (!c || n == sizeof(data) || count == 1024)
            return error("sort", "expected text up to 16 KiB and 1024 lines");
        if (c >= 0 && c != '\n') {
            data[n++] = c;
            continue;
        }
        data[n++] = 0;
        unsigned pos = count++;
        while (pos && strcmp(rows[pos - 1], data + start) > 0) {
            rows[pos] = rows[pos - 1];
            pos--;
        }
        rows[pos] = data + start;
        start = n;
    }
    for (unsigned i = 0; i < count; i++)
        if (!out(rows[reverse ? count - i - 1 : i]) || !out("\n"))
            return 1;
    return 0;
}
