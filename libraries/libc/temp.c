#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>

static void candidate(char *name)
{
    static unsigned counter;
    unsigned id = __atomic_add_fetch(&counter, 1, __ATOMIC_RELAXED);
    snprintf(name, L_tmpnam, "/tmp/t%08x-%08x", (unsigned)getpid(), id);
}

char *tmpnam(char *name)
{
    static char fallback[L_tmpnam];
    if (!name)
        name = fallback;
    struct stat st;
    for (int i = 0; i < 64; i++) {
        candidate(name);
        if (stat(name, &st))
            return errno == ENOENT ? name : NULL;
    }
    errno = EEXIST;
    return NULL;
}

FILE *tmpfile(void)
{
    char name[L_tmpnam];
    for (int i = 0; i < 64; i++) {
        candidate(name);
        FILE *f = fopen(name, "w+bx");
        if (f) {
            if (!unlink(name))
                return f;
            fclose(f);
            return NULL;
        }
        if (errno != EEXIST)
            break;
    }
    return NULL;
}
