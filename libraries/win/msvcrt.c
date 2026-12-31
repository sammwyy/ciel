#include <stdio.h>
#include <stdlib.h>
#include "bridge.h"

static const ciel_win_env_t *env;
static int fmode, commode;
static char *command, *empty_env[] = {NULL};

int ciel_win_init(const ciel_win_env_t *runtime)
{
    env = runtime;
    command = env->command_line;
    return 0;
}

static int __getmainargs(int *argc, char ***argv, char ***environment, int expand, void *startup)
{
    (void)expand; (void)startup;
    *argc = env->argc;
    *argv = env->argv;
    *environment = empty_env;
    return 0;
}

static void __set_app_type(int type) { (void)type; }
static int *__p__fmode(void) { return &fmode; }
static int *__p__commode(void) { return &commode; }

typedef void (*initializer_t)(void);
static void _initterm(initializer_t *first, initializer_t *end)
{
    for (; first < end; first++)
        if (*first)
            (*first)();
}

/* MSVCRT clients use 32-byte strides from __iob_func(). Other FILE
 * pointers are opaque results of the shared Ciel libc's fopen. */
static unsigned char iob[3][32];
static void *__iob_func(void) { return iob; }

static FILE *stream(void *p)
{
    if (p == iob[0]) return stdin;
    if (p == iob[1]) return stdout;
    if (p == iob[2]) return stderr;
    return p;
}

static int crt_fprintf(void *file, const char *format, ...)
{
    va_list ap;
    va_start(ap, format);
    int result = vfprintf(stream(file), format, ap);
    va_end(ap);
    return result;
}

static size_t crt_fread(void *p, size_t size, size_t count, void *file)
{
    return fread(p, size, count, stream(file));
}

static size_t crt_fwrite(const void *p, size_t size, size_t count, void *file)
{
    return fwrite(p, size, count, stream(file));
}

static int crt_fclose(void *file) { return fclose(stream(file)); }

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol)
        return NULL;
    EXPORT(puts); EXPORT(printf); EXPORT(sprintf); EXPORT(snprintf);
    EXPORT_AS("_snprintf", snprintf); EXPORT_AS("fprintf", crt_fprintf);
    EXPORT(malloc); EXPORT(calloc); EXPORT(realloc); EXPORT(free);
    EXPORT(memcpy); EXPORT(memmove); EXPORT(memset); EXPORT(strlen);
    EXPORT(strcmp); EXPORT(strncmp); EXPORT(strcpy); EXPORT(strncpy);
    EXPORT(fopen); EXPORT_AS("fread", crt_fread); EXPORT_AS("fwrite", crt_fwrite);
    EXPORT_AS("fclose", crt_fclose); EXPORT(exit); EXPORT(_exit);
    EXPORT(__getmainargs); EXPORT(__set_app_type); EXPORT(_initterm);
    EXPORT(__p__fmode); EXPORT(__p__commode); EXPORT_AS("_acmdln", &command);
    EXPORT(__iob_func); EXPORT_AS("_iob", iob);
    return NULL;
}
