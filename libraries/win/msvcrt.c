#include <errno.h>
#include <locale.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include "bridge.h"
#include "wide.h"

static const ciel_win_env_t *env;
static int fmode, commode;
static char *command, *empty_env[] = {NULL};
static char **initial_env = empty_env;
static int mb_max = 4;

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
static int crt_fputc(int c, void *file) { return fputc(c, stream(file)); }
static int crt_fputs(const char *text, void *file) { return fputs(text, stream(file)); }
static int crt_fflush(void *file) { return fflush(stream(file)); }
static int crt_fgetc(void *file) { return fgetc(stream(file)); }
static int crt_fseek(void *file, long off, int origin) { return fseek(stream(file), off, origin); }
static long crt_ftell(void *file) { return ftell(stream(file)); }
static int crt_vfprintf(void *file, const char *fmt, va_list args)
{
    return vfprintf(stream(file), fmt, args);
}

static initializer_t cleanup[32];
static unsigned count;
static initializer_t on_exit(initializer_t fn)
{
    if (!fn || count == sizeof(cleanup) / sizeof(cleanup[0]))
        return NULL;
    cleanup[count++] = fn;
    return fn;
}
static void cexit(void)
{
    while (count)
        cleanup[--count]();
    fflush(NULL);
}
static void crt_exit(int status) { cexit(); exit(status); }
static void fatal(int code) { fprintf(stderr, "CRT error %d\n", code); _exit(255); }
static void math_handler(void *fn) { (void)fn; }
/* No parallel Win32 threads are exposed. */
static void crt_lock(int slot) { (void)slot; }
static int *crt_errno(void) { return &errno; }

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
    EXPORT_AS("fclose", crt_fclose); EXPORT_AS("exit", crt_exit); EXPORT(_exit);
    EXPORT_AS("fputc", crt_fputc); EXPORT_AS("fputs", crt_fputs); EXPORT_AS("fflush", crt_fflush);
    EXPORT_AS("fgetc", crt_fgetc); EXPORT_AS("fseek", crt_fseek); EXPORT_AS("ftell", crt_ftell);
    EXPORT_AS("vfprintf", crt_vfprintf); EXPORT_AS("wcslen", wide_length);
    EXPORT_AS("__initenv", &initial_env); EXPORT_AS("__mb_cur_max", &mb_max);
    EXPORT_AS("_errno", crt_errno); EXPORT_AS("_cexit", cexit); EXPORT_AS("_onexit", on_exit);
    EXPORT_AS("_amsg_exit", fatal); EXPORT_AS("__setusermatherr", math_handler);
    EXPORT_AS("_lock", crt_lock); EXPORT_AS("_unlock", crt_lock);
    EXPORT(localeconv); EXPORT(setlocale); EXPORT(signal); EXPORT(abort); EXPORT(atoi);
    EXPORT(strchr); EXPORT(strrchr); EXPORT(strstr); EXPORT(strerror); EXPORT(memcmp);
    EXPORT(strcat); EXPORT(strtol); EXPORT(strtoul); EXPORT(getenv); EXPORT(putchar); EXPORT(getchar);
    EXPORT(__getmainargs); EXPORT(__set_app_type); EXPORT(_initterm);
    EXPORT(__p__fmode); EXPORT(__p__commode); EXPORT_AS("_acmdln", &command);
    EXPORT(__iob_func); EXPORT_AS("_iob", iob);
    return NULL;
}
