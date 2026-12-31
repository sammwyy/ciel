#include <ciel/api.h>
#include <ciel/winbridge.h>
#include <ctype.h>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <pe32.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "settings.h"

enum { PAGE = 4096, MIN_STACK = 256 * 1024, MAX_STACK = 8 * 1024 * 1024, MAX_DEPTH = 16 };

typedef struct module {
    struct module *next;
    char name[CIEL_NAME_MAX];
    void *handle;
    __typeof__(ciel_win_resolve) *resolve;
    pe32_image_t image;
} module_t;

static module_t *modules;
static pe32_image_t exe;
static ciel_win_env_t env;
static bool trace, info;
static unsigned depth;

extern int win_stack_call(void *top, int (*start)(void));
static uintptr_t resolve_import(void *ctx, const char *dll, const char *name, uint16_t ordinal);

static bool same(const char *a, const char *b)
{
    while (*a && tolower(*a) == tolower(*b)) {
        a++;
        b++;
    }
    return tolower(*a) == tolower(*b);
}

static bool normalize(const char *name, char *out)
{
    size_t n = strlen(name);
    if (n >= 4 && same(name + n - 4, ".dll"))
        n -= 4;
    if (!n || n + sizeof("win/lib.so.1") > CIEL_NAME_MAX)
        return false;
    for (unsigned i = 0; i < n; i++) {
        if (!isalnum(name[i]) && name[i] != '_' && name[i] != '-')
            return false;
        out[i] = tolower(name[i]);
    }
    out[n] = 0;
    return true;
}

static void *symbol(void *handle, const char *name, uint16_t ordinal)
{
    if (!handle)
        return NULL;
    if (handle == exe.base)
        return pe32_export(&exe, name, ordinal);
    for (module_t *m = modules; m; m = m->next)
        if (m->handle == handle)
            return m->resolve ? m->resolve(name, ordinal) : pe32_export(&m->image, name, ordinal);
    return NULL;
}

static pe32_error_t link_image(pe32_image_t *im)
{
    pe32_error_t error = pe32_relocate(im, (uintptr_t)im->base);
    if (!error)
        error = pe32_imports(im, resolve_import, NULL, true);
    return error ? error : pe32_protect(im);
}

/* Search only beside the executable, never along PATH or in a directory
 * supplied by an import descriptor. Preserve the actual filesystem case. */
static int open_dll(const char *stem)
{
    char path[CIEL_PATH_MAX], leaf[CIEL_NAME_MAX];
    const char *slash = strrchr(env.argv[0], '/');
    size_t prefix = slash ? (size_t)(slash - env.argv[0]) + 1 : 0;
    snprintf(leaf, sizeof(leaf), "%s.dll", stem);
    if (prefix + strlen(leaf) >= sizeof(path))
        return -1;
    memcpy(path, env.argv[0], prefix);
    path[prefix] = 0;
    DIR *dir = opendir(prefix ? path : ".");
    if (!dir)
        return -1;
    int fd = -1;
    struct dirent *entry;
    while ((entry = readdir(dir))) {
        if (same(entry->d_name, leaf)) {
            strcpy(path + prefix, entry->d_name);
            fd = open(path, O_RDONLY);
            break;
        }
    }
    closedir(dir);
    return fd;
}

static void *load_dll(module_t *m)
{
    int fd = open_dll(m->name);
    if (fd < 0)
        return NULL;
    pe32_image_t *im = &m->image;
    pe32_error_t error = pe32_map(im, fd);
    close(fd);
    if (!error)
        error = im->dll ? link_image(im) : PE32_ERR_FORMAT;
    if (error) {
        fprintf(stderr, "[win] %s.dll: %s\n", m->name, pe32_error(error));
        return NULL;
    }
    m->handle = im->base;
    if (im->entry) {
        typedef int (CIEL_WINAPI *dll_main_t)(void *, unsigned, void *);
        dll_main_t attach = (dll_main_t)(im->base + im->entry);
        if (!attach(im->base, 1, NULL))
            return NULL;
    }
    return im->base;
}

static void *load_module(module_t *m)
{
    char path[CIEL_NAME_MAX];
    snprintf(path, sizeof(path), "win/lib%s.so.1", m->name);
    void *bridge = dlopen(path, RTLD_NOW);
    if (!bridge) {
        path[strlen(path) - 2] = 0;
        bridge = dlopen(path, RTLD_NOW);
    }
    if (!bridge)
        return load_dll(m);
    m->resolve = dlsym(bridge, "ciel_win_resolve");
    __typeof__(ciel_win_init) *init = dlsym(bridge, "ciel_win_init");
    if (!m->resolve || (init && init(&env))) {
        dlclose(bridge);
        return NULL;
    }
    return bridge;
}

static void *module(const char *name, int load)
{
    const char *slash = strrchr(env.argv[0], '/');
    if (!name || same(name, slash ? slash + 1 : env.argv[0]))
        return exe.base;
    char stem[CIEL_NAME_MAX];
    if (!normalize(name, stem))
        return NULL;
    module_t **link = &modules;
    while (*link) {
        if (!strcmp((*link)->name, stem))
            return (*link)->handle;
        link = &(*link)->next;
    }
    if (!load || depth >= MAX_DEPTH)
        return NULL;
    module_t *m = calloc(1, sizeof(*m));
    if (!m)
        return NULL;
    strcpy(m->name, stem);
    *link = m; /* A dependency cycle sees an unresolved handle, not recursion. */
    depth++;
    m->handle = load_module(m);
    depth--;
    if (!m->handle) {
        *link = m->next;
        pe32_unmap(&m->image);
        free(m);
        return NULL;
    }
    if (trace)
        fprintf(stderr, "[win] loaded %s.dll (%s)\n", stem, m->resolve ? "bridge" : "PE32");
    return m->handle;
}

static uintptr_t resolve_import(void *ctx, const char *dll, const char *name, uint16_t ordinal)
{
    (void)ctx;
    uintptr_t result = info ? 1 : (uintptr_t)symbol(module(dll, 1), name, ordinal);
    if (info || trace || !result) {
        char number[12];
        if (!name) {
            snprintf(number, sizeof(number), "#%u", ordinal);
            name = number;
        }
        fprintf(info ? stdout : stderr, "[win] %s %s!%s\n",
                info ? "import" : result ? "resolved" : "unimplemented", dll, name);
    }
    return result;
}

static int start(void)
{
    pe32_error_t error = link_image(&exe);
    if (error) {
        fprintf(stderr, "[win] %s\n", pe32_error(error));
        return 1;
    }
    int (CIEL_WINAPI *entry)(void) = (void *)(exe.base + exe.entry);
    return entry();
}

/* Quote according to the CRT rule: double runs of backslashes only
 * before a quote (including the closing delimiter). */
static char *command_line(int argc, char **argv)
{
    size_t bytes = 1;
    for (int i = 0; i < argc; i++)
        bytes += 2 * strlen(argv[i]) + 3;
    char *line = malloc(bytes);
    if (!line)
        return NULL;
    char *out = line;
    for (int i = 0; i < argc; i++) {
        const char *arg = argv[i];
        if (i)
            *out++ = ' ';
        if (*arg && !strpbrk(arg, " \t\"")) {
            strcpy(out, arg);
            out += strlen(arg);
            continue;
        }
        *out++ = '"';
        for (;;) {
            unsigned n = 0;
            while (*arg == '\\') {
                arg++;
                n++;
            }
            if (!*arg || *arg == '"')
                n = 2 * n + !!*arg;
            memset(out, '\\', n);
            out += n;
            if (!*arg)
                break;
            *out++ = *arg++;
        }
        *out++ = '"';
    }
    *out = 0;
    return line;
}

static const void *resource(void *handle, unsigned type, unsigned id, unsigned *size)
{
    if (!handle || handle == exe.base)
        return pe32_resource(&exe, type, id, size);
    for (module_t *m = modules; m; m = m->next)
        if (m->image.base == handle)
            return pe32_resource(&m->image, type, id, size);
    return NULL;
}

static unsigned query(const void *p, ciel_win_memory_t *out)
{
    const pe32_image_t *im = &exe;
    for (module_t *m = modules; (uintptr_t)p - (uintptr_t)im->base >= im->size; m = m->next) {
        if (!m)
            return 0;
        im = &m->image;
    }
    unsigned rva = (uintptr_t)p - (uintptr_t)im->base, flags = 0;
    pe32_range_t range = {0, im->headers};
    if (rva >= im->headers && !pe32_section_at(im, rva, &range, &flags))
        return 0;
    unsigned prot = flags & 0x80000000 ? 4 : 2;
    if (flags & 0x20000000)
        prot <<= 4;
    *out = (ciel_win_memory_t){im->base + range.rva, im->base, prot,
                              (range.size + 4095) & ~4095u, 0x1000, prot, 0x1000000};
    return sizeof(*out);
}

static int execute(void)
{
    /* Reserve virtual space only. MinGW's stack probes touch pages as the
     * program actually needs them, including frames larger than 256 KiB. */
    if (exe.stack_reserve > MAX_STACK) {
        fprintf(stderr, "[win] stack reserve exceeds 8 MiB\n");
        return 1;
    }
    unsigned reserve = (exe.stack_reserve + PAGE - 1) & ~(PAGE - 1);
    if (reserve < MIN_STACK)
        reserve = MIN_STACK;
    uint8_t *stack = mmap(NULL, reserve + PAGE, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANON, -1, 0);
    uint32_t *teb = mmap(NULL, PAGE, PROT_READ | PROT_WRITE,
                         MAP_PRIVATE | MAP_ANON | MAP_POPULATE, -1, 0);
    env.command_line = command_line(env.argc, env.argv);
    if (!env.command_line || stack == MAP_FAILED || teb == MAP_FAILED ||
        mprotect(stack, PAGE, PROT_NONE)) {
        fprintf(stderr, "[win] cannot allocate execution context\n");
        return 1;
    }
    uint8_t *top = stack + PAGE + reserve;
    uint32_t *peb = teb + 0x100 / 4;
    teb[0] = UINT32_MAX;
    teb[1] = (uintptr_t)top;
    teb[2] = (uintptr_t)(stack + PAGE);
    teb[0x18 / 4] = (uintptr_t)teb;
    teb[0x20 / 4] = getpid();
    teb[0x24 / 4] = getpid();
    teb[0x2c / 4] = (uintptr_t)(teb + 0xe10 / 4);
    teb[0x30 / 4] = (uintptr_t)peb;
    peb[2] = (uintptr_t)exe.base;
    if (ciel_set_fs_base(teb)) {
        fprintf(stderr, "[win] cannot set thread segment\n");
        return 1;
    }
    int status = win_stack_call(top, start);
    ciel_set_fs_base(NULL);
    return status;
}

int main(int argc, char **argv)
{
    int arg = 1;
    while (arg < argc) {
        if (!strcmp(argv[arg], "--trace"))
            trace = true;
        else if (!strcmp(argv[arg], "--info"))
            info = true;
        else
            break;
        arg++;
    }
    int status = winrun_settings(argc, argv, info);
    if (status >= 0)
        return status;
    if (arg == argc) {
        fprintf(stderr, "usage: winrun [--trace] [--info] program.exe [args...]\n");
        return 2;
    }
    env = (ciel_win_env_t){argc - arg, argv + arg, NULL, module, symbol, query, resource};
    int fd = open(argv[arg], O_RDONLY);
    if (fd < 0) {
        perror(argv[arg]);
        return 1;
    }
    pe32_error_t error = pe32_map(&exe, fd);
    close(fd);
    if (!error && info) {
        printf("PE32 i386 %s base=%08x entry=%08x size=%u sections=%u reloc=%u\n",
               exe.dll ? "DLL" : "EXE", exe.preferred, exe.entry, exe.size, exe.count, exe.relocs.size);
        error = pe32_imports(&exe, resolve_import, NULL, false);
    } else if (!error && exe.dll)
        error = PE32_ERR_FORMAT;
    if (error)
        fprintf(stderr, "[win] %s: %s\n", argv[arg], pe32_error(error));
    return error ? 1 : info ? 0 : execute();
}
