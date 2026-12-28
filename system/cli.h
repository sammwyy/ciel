#pragma once
#include <ciel/api.h>
#include <ciel/string.h>
#include <ciel/version.h>
#include <stdbool.h>
#include <unistd.h>

static inline bool eq(const char *a, const char *b) { return !strcmp(a, b); }

static inline bool write_all(int fd, const char *s, unsigned n)
{
    while (n) {
        int sent = write(fd, s, n);
        if (sent <= 0)
            return false;
        s += sent;
        n -= sent;
    }
    return true;
}

static inline bool text(int fd, const char *s) { return write_all(fd, s, strlen(s)); }
static inline bool out(const char *s) { return text(1, s); }
static inline bool number(unsigned n)
{
    char s[11];
    ciel_u32(s, n);
    return out(s);
}
static inline int decimal(const char *s)
{
    if (!s || !*s)
        return -1;
    unsigned v = 0;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || v > (2147483647u - (*s - '0')) / 10)
            return -1;
        v = v * 10 + *s - '0';
    }
    return v;
}
static inline int error(const char *name, const char *message)
{
    text(2, name);
    text(2, ": ");
    text(2, message);
    text(2, "\n");
    return 1;
}
static inline const char *leaf(const char *path)
{
    const char *base = path;
    for (; *path; path++)
        if (*path == '/')
            base = path + 1;
    return base;
}

typedef struct {
    const char *name, *args, *description;
} command_help_t;

static inline bool help_flag(const char *arg)
{
    return eq(arg, "--help") || eq(arg, "-h");
}

static inline int command_help(const command_help_t *cmd, int fd)
{
    bool color = ciel_tty(fd, CIEL_TTY_COLOR, 0) == 1;
    if (!text(fd, color ? "\033[96mUsage:\033[0m " : "Usage: ") ||
        !text(fd, cmd->name) || (*cmd->args && (!text(fd, " ") || !text(fd, cmd->args))) ||
        !text(fd, "\n"))
        return 1;
    if (fd == 2) {
        text(fd, "Try 'help ");
        text(fd, cmd->name);
        text(fd, "'.\n");
        return 2;
    }
    return !out(cmd->description) || !out("\n");
}
