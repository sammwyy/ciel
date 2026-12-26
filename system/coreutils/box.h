#pragma once
#include "../cli.h"

#define LOCAL(name, entry, usage) int cmd_##entry(int argc, char **argv);
#define NET(...)
#include "../commands.def"
#undef LOCAL
#undef NET

/* Bits correspond to positions in allowed. */
static inline int options(int argc, char **argv, const char *allowed, unsigned *flags)
{
    *flags = 0;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (eq(argv[i], "--"))
            return i + 1;
        for (const char *c = argv[i] + 1; *c; c++) {
            unsigned bit = 0;
            while (allowed[bit] && *c != allowed[bit])
                bit++;
            if (!allowed[bit])
                return -1;
            *flags |= 1u << bit;
        }
    }
    return i;
}
