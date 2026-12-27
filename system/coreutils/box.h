#pragma once
#include "../cli.h"

#define LOCAL(name, entry, ...) int cmd_##entry(int argc, char **argv);
#define NET(...)
#include "../commands.def"
#undef LOCAL
#undef NET

/* Resolve long names only in the command's own option set: -r means
 * reverse for sort, but recursive for rm and cp. */
static inline const char *long_option(const char *allowed, const char *name)
{
    static const struct { const char *set, *name, *flag; } names[] = {
        {"la1h", "all", "a"}, {"la1h", "human-readable", "h"},
        {"rRf", "recursive", "r"}, {"rRf", "force", "f"}, {"f", "force", "f"},
        {"p", "parents", "p"}, {"r", "reverse", "r"},
        {"invc", "ignore-case", "i"}, {"invc", "line-number", "n"},
        {"invc", "invert-match", "v"}, {"invc", "count", "c"},
        {"lwc", "lines", "l"}, {"lwc", "words", "w"}, {"lwc", "bytes", "c"},
    };
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++)
        if (eq(allowed, names[i].set) && eq(name, names[i].name))
            return names[i].flag;
    return NULL;
}

/* Bits correspond to positions in allowed. */
static inline int options(int argc, char **argv, const char *allowed, unsigned *flags)
{
    *flags = 0;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (eq(argv[i], "--"))
            return i + 1;
        const char *c = argv[i] + 1;
        if (*c == '-' && !(c = long_option(allowed, c + 1)))
            return -1;
        for (; *c; c++) {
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
