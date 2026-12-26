#pragma once
#include <ciel/api.h>
#include <ciel/string.h>
#include <ciel/version.h>
#include <stdbool.h>

static inline bool eq(const char *a, const char *b) { return !strcmp(a, b); }

static inline bool write_all(int fd, const char *s, unsigned n)
{
    while (n) {
        int sent = ciel_write(fd, s, n);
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
