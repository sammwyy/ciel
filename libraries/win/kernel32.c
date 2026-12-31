#include <ciel/api.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "bridge.h"
#include "wide.h"

static const ciel_win_env_t *env;

int ciel_win_init(const ciel_win_env_t *runtime)
{
    env = runtime;
    return 0;
}

static void WINAPI ExitProcess(unsigned status) { exit(status); }
static char *WINAPI GetCommandLineA(void) { return env->command_line; }
static void *WINAPI GetModuleHandleA(const char *name) { return env->module(name, 0); }
static void *WINAPI LoadLibraryA(const char *name) { return env->module(name, 1); }
static void *WINAPI GetModuleHandleW(const wide_t *name)
{
    char text[CIEL_NAME_MAX];
    if (!name)
        return GetModuleHandleA(NULL);
    return narrow(name, text, sizeof(text)) ? GetModuleHandleA(text) : NULL;
}

static void *WINAPI LoadLibraryW(const wide_t *name)
{
    char text[CIEL_NAME_MAX];
    return narrow(name, text, sizeof(text)) ? LoadLibraryA(text) : NULL;
}

/* Module references are pinned until process exit. */
static int WINAPI FreeLibrary(void *handle) { return handle != NULL; }
static void *WINAPI GetProcAddress(void *module, const char *name)
{
    uintptr_t id = (uintptr_t)name;
    return id <= 65535 ? env->symbol(module, NULL, id) : env->symbol(module, name, 0);
}

static unsigned WINAPI GetLastError(void)
{
    unsigned value;
    __asm__ volatile("movl %%fs:0x34, %0" : "=r"(value));
    return value;
}

static void WINAPI SetLastError(unsigned value)
{
    __asm__ volatile("movl %0, %%fs:0x34" : : "r"(value) : "memory");
}

typedef struct resource {
    struct resource *next;
    const void *data;
    unsigned size;
} resource_t;

static resource_t *WINAPI FindResourceA(void *module, unsigned name, unsigned type)
{
    static resource_t *resources;
    unsigned size;
    const void *data = env->resource(module, type, name, &size);
    if (!data) {
        SetLastError(1814);
        return NULL;
    }
    for (resource_t *r = resources; r; r = r->next)
        if (r->data == data && r->size == size)
            return r;
    resource_t *r = malloc(sizeof(*r));
    if (r) {
        *r = (resource_t){resources, data, size};
        resources = r;
    }
    return r;
}
static unsigned WINAPI SizeofResource(void *module, resource_t *r)
{
    (void)module;
    return r ? r->size : 0;
}
static const void *WINAPI LoadResource(void *module, resource_t *r)
{
    (void)module;
    return r ? r->data : NULL;
}
static void *WINAPI LockResource(void *data) { return data; }

static void file_error(void)
{
    switch (errno) {
    case ENOENT: SetLastError(2); break;
    case EBADF: SetLastError(6); break;
    case EEXIST: SetLastError(80); break;
    case EINVAL: SetLastError(87); break;
    default: SetLastError(5); break;
    }
}

static int WINAPI MultiByteToWideChar(unsigned cp, unsigned flags, const char *in, int n,
                                      wide_t *out, int capacity)
{
    (void)flags;
    if ((cp && cp != 65001) || !in || n < -1 || !n || capacity < 0) {
        SetLastError(87);
        return 0;
    }
    int result = from_utf8(in, n == -1 ? strlen(in) + 1 : (unsigned)n, out, capacity);
    if (!result)
        SetLastError(capacity ? 122 : 1113);
    return result;
}

static int WINAPI WideCharToMultiByte(unsigned cp, unsigned flags, const wide_t *in, int n,
                                      char *out, int capacity, const char *fallback, int *used)
{
    (void)flags; (void)fallback;
    if ((cp && cp != 65001) || !in || n < -1 || !n || capacity < 0) {
        SetLastError(87);
        return 0;
    }
    if (used)
        *used = 0;
    int result = to_utf8(in, n == -1 ? wide_length(in) + 1 : (unsigned)n, out, capacity);
    if (!result)
        SetLastError(capacity ? 122 : 1113);
    return result;
}

static unsigned WINAPI GetACP(void) { return 65001; }
static int WINAPI IsDBCSLeadByteEx(unsigned cp, unsigned char ch)
{
    return cp == 932 && ((ch >= 0x81 && ch <= 0x9f) || (ch >= 0xe0 && ch <= 0xfc));
}

static wide_t *WINAPI GetCommandLineW(void)
{
    static wide_t *line;
    if (!line) {
        unsigned n = strlen(env->command_line) + 1;
        line = calloc(n, sizeof(*line));
        if (line)
            from_utf8(env->command_line, n, line, n);
    }
    return line;
}

static int path_name(const char *path, char *out)
{
    if (!path)
        return 0;
    if ((path[0] == 'C' || path[0] == 'c') && path[1] == ':' &&
        (path[2] == '\\' || path[2] == '/'))
        path += 2;
    if (!*path || strlen(path) >= CIEL_PATH_MAX)
        return 0;
    for (; *path; path++, out++)
        *out = *path == '\\' ? '/' : *path;
    *out = 0;
    return 1;
}

/* Offset descriptors so that NULL is never a valid handle. */
static unsigned WINAPI GetStdHandle(unsigned index)
{
    if (index == (unsigned)-10) return 1;
    if (index == (unsigned)-11) return 2;
    if (index == (unsigned)-12) return 3;
    SetLastError(6);
    return ~0u;
}

static int transfer(unsigned h, void *data, unsigned bytes, unsigned *done, void *async, int out)
{
    if (done)
        *done = 0;
    if (async) {
        SetLastError(50);
        return 0;
    }
    int n = out ? write(h - 1, data, bytes) : read(h - 1, data, bytes);
    if (n < 0) {
        file_error();
        return 0;
    }
    if (done)
        *done = n;
    return 1;
}

static int WINAPI WriteFile(unsigned h, void *data, unsigned n, unsigned *done, void *async)
{
    return transfer(h, data, n, done, async, 1);
}

static int WINAPI ReadFile(unsigned h, void *data, unsigned n, unsigned *done, void *async)
{
    return transfer(h, data, n, done, async, 0);
}

static unsigned WINAPI CreateFileA(const char *path, unsigned access, unsigned share,
                                   void *security, unsigned disposition, unsigned flags, void *model)
{
    (void)share; (void)security; (void)flags; (void)model;
    int mode = access & 0x40000000 ? (access & 0x80000000 ? O_RDWR : O_WRONLY) : O_RDONLY;
    switch (disposition) {
    case 1: mode |= O_CREAT | O_EXCL; break;
    case 2: mode |= O_CREAT | O_TRUNC; break;
    case 3: break;
    case 4: mode |= O_CREAT; break;
    case 5: mode |= O_TRUNC; break;
    default: SetLastError(87); return ~0u;
    }
    char native[CIEL_PATH_MAX];
    if (!path_name(path, native)) {
        SetLastError(123);
        return ~0u;
    }
    int fd = open(native, mode, 0666);
    if (fd < 0) {
        file_error();
        return ~0u;
    }
    return fd + 1;
}

static unsigned WINAPI CreateFileW(const wide_t *path, unsigned access, unsigned share,
                                   void *security, unsigned disposition, unsigned flags, void *model)
{
    char name[CIEL_PATH_MAX];
    return narrow(path, name, sizeof(name)) ?
        CreateFileA(name, access, share, security, disposition, flags, model) : ~0u;
}

static unsigned WINAPI GetFileAttributesA(const char *path)
{
    char name[CIEL_PATH_MAX];
    struct stat st;
    if (!path_name(path, name) || stat(name, &st)) {
        file_error();
        return ~0u;
    }
    return S_ISDIR(st.st_mode) ? 16 : 128;
}

static unsigned WINAPI GetFileAttributesW(const wide_t *path)
{
    char name[CIEL_PATH_MAX];
    return narrow(path, name, sizeof(name)) ? GetFileAttributesA(name) : ~0u;
}

static int WINAPI DeleteFileA(const char *path)
{
    char name[CIEL_PATH_MAX];
    if (path_name(path, name) && !unlink(name))
        return 1;
    file_error();
    return 0;
}

static int WINAPI DeleteFileW(const wide_t *path)
{
    char name[CIEL_PATH_MAX];
    return narrow(path, name, sizeof(name)) && DeleteFileA(name);
}

static int WINAPI FlushFileBuffers(unsigned handle) { return !fsync(handle - 1); }

static unsigned WINAPI GetModuleFileNameA(void *handle, char *out, unsigned size)
{
    if ((handle && handle != GetModuleHandleA(NULL)) || !out || !size)
        return 0;
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_CWD, env->argv[0], path, sizeof(path)))
        return 0;
    unsigned len = strlcpy(out, path, size);
    return len < size ? len : size;
}

static int WINAPI CloseHandle(unsigned h)
{
    if (!close(h - 1))
        return 1;
    file_error();
    return 0;
}

static unsigned WINAPI SetFilePointer(unsigned h, int low, int *high, unsigned origin)
{
    off_t distance = high ? (off_t)(((uint64_t)*high << 32) | (unsigned)low) : low;
    off_t pos = lseek(h - 1, distance, origin);
    if (pos < 0) {
        file_error();
        return ~0u;
    }
    if (high)
        *high = pos >> 32;
    SetLastError(0);
    return pos;
}

static unsigned WINAPI GetFileSize(unsigned h, unsigned *high)
{
    struct stat st;
    if (fstat(h - 1, &st)) {
        file_error();
        return ~0u;
    }
    if (high)
        *high = st.st_size >> 32;
    SetLastError(0);
    return st.st_size;
}

typedef struct { unsigned size, pad; } block_t;
static int heap;
static void *WINAPI GetProcessHeap(void) { return &heap; }

static void *WINAPI HeapReAlloc(void *handle, unsigned flags, void *ptr, unsigned size)
{
    if (handle != &heap || size > UINT32_MAX - sizeof(block_t))
        return NULL;
    block_t *block = ptr ? (block_t *)ptr - 1 : NULL;
    unsigned old = block ? block->size : 0;
    block = realloc(block, sizeof(*block) + size);
    if (!block)
        return NULL;
    block->size = size;
    if ((flags & 8) && size > old)
        memset((char *)(block + 1) + old, 0, size - old);
    return block + 1;
}

static void *WINAPI HeapAlloc(void *handle, unsigned flags, unsigned size)
{
    return HeapReAlloc(handle, flags, NULL, size);
}

static int WINAPI HeapFree(void *handle, unsigned flags, void *ptr)
{
    (void)flags;
    if (handle != &heap)
        return 0;
    if (ptr)
        free((block_t *)ptr - 1);
    return 1;
}

typedef struct region {
    struct region *next;
    void *base;
    unsigned size, protection;
} region_t;

static region_t *regions;

static void *WINAPI VirtualAlloc(void *address, unsigned size, unsigned type, unsigned protect)
{
    int prot;
    switch (protect) {
    case 1: prot = PROT_NONE; break;
    case 2: case 0x10: case 0x20: prot = PROT_READ; break;
    case 4: case 0x40: prot = PROT_READ | PROT_WRITE; break;
    default: SetLastError(87); return NULL;
    }
    if (!size || !(type & 0x3000)) {
        SetLastError(87);
        return NULL;
    }
    if (address) {
        for (region_t *r = regions; r; r = r->next) {
            uintptr_t off = (uintptr_t)address - (uintptr_t)r->base;
            if (type == 0x1000 && off < r->size && size <= r->size - off &&
                !mprotect(address, size, prot))
                return address;
        }
        SetLastError(487);
        return NULL;
    }
    region_t *r = malloc(sizeof(*r));
    if (r) {
        r->base = mmap(NULL, size, type & 0x1000 ? prot : PROT_NONE,
                       MAP_PRIVATE | MAP_ANON, -1, 0);
        if (r->base != MAP_FAILED) {
            r->size = size;
            r->protection = protect;
            r->next = regions;
            regions = r;
            return r->base;
        }
        free(r);
    }
    SetLastError(8);
    return NULL;
}

static int WINAPI VirtualFree(void *base, unsigned size, unsigned type)
{
    for (region_t **link = &regions; *link; link = &(*link)->next) {
        region_t *r = *link;
        if (r->base == base && !size && type == 0x8000 && !munmap(base, r->size)) {
            *link = r->next;
            free(r);
            return 1;
        }
    }
    SetLastError(87);
    return 0;
}

static unsigned WINAPI GetTickCount(void)
{
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC, &now) ? 0 :
           (unsigned)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

static void WINAPI Sleep(unsigned ms)
{
    if (ms)
        nanosleep(&(struct timespec){ms / 1000, (ms % 1000) * 1000000}, NULL);
    else
        sched_yield();
}

static unsigned WINAPI GetVersion(void) { return 0x0a280105; }
static unsigned WINAPI GetCurrentProcessId(void) { return getpid(); }
static unsigned WINAPI GetCurrentThreadId(void) { return getpid(); }
static unsigned WINAPI GetCurrentProcess(void) { return ~0u; }

/* The runtime currently exposes just its main thread. Critical sections
 * still track recursion for code in the MinGW startup and termination paths. */
typedef struct { void *debug; int count, recursion; unsigned owner, semaphore, spin; } critical_t;
static void WINAPI InitializeCriticalSection(critical_t *cs) { *cs = (critical_t){.count = -1}; }
static void WINAPI EnterCriticalSection(critical_t *cs)
{
    cs->count++;
    cs->recursion++;
    cs->owner = GetCurrentThreadId();
}
static void WINAPI LeaveCriticalSection(critical_t *cs)
{
    if (cs->recursion && !--cs->recursion)
        cs->owner = 0;
    cs->count = cs->recursion - 1;
}
static void WINAPI DeleteCriticalSection(critical_t *cs) { *cs = (critical_t){0}; }
static void *WINAPI SetUnhandledExceptionFilter(void *next)
{
    static void *filter;
    void *old = filter;
    filter = next;
    return old;
}

static void WINAPI GetSystemTimeAsFileTime(uint64_t *ticks)
{
    struct timespec ts = {0};
    clock_gettime(CLOCK_REALTIME, &ts);
    *ticks = (ts.tv_sec + 11644473600ULL) * 10000000 + ts.tv_nsec / 100;
}

static int WINAPI QueryPerformanceCounter(uint64_t *counter)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts))
        return 0;
    *counter = ts.tv_sec * 1000000ULL + ts.tv_nsec / 1000;
    return 1;
}
static int WINAPI QueryPerformanceFrequency(uint64_t *freq) { *freq = 1000000; return 1; }

static unsigned WINAPI VirtualQuery(const void *p, ciel_win_memory_t *out, unsigned bytes)
{
    if (!out || bytes < sizeof(*out))
        return 0;
    for (region_t *r = regions; r; r = r->next)
        if ((uintptr_t)p - (uintptr_t)r->base < r->size) {
            *out = (ciel_win_memory_t){r->base, r->base, r->protection, r->size, 0x1000, r->protection, 0x20000};
            return sizeof(*out);
        }
    return env->query ? env->query(p, out) : 0;
}

static int WINAPI VirtualProtect(void *base, unsigned size, unsigned flags, unsigned *old)
{
    ciel_win_memory_t m;
    if (!old || !size || !VirtualQuery(base, &m, sizeof(m)) ||
        size > m.size - ((uintptr_t)base - (uintptr_t)m.base))
        return 0;
    int prot;
    switch (flags) {
    case 1: prot = PROT_NONE; break;
    case 2: case 0x10: case 0x20: prot = PROT_READ; break;
    case 4: case 0x40: prot = PROT_READ | PROT_WRITE; break;
    default: return 0;
    }
    unsigned off = (uintptr_t)base & 4095;
    if (mprotect((char *)base - off, size + off, prot))
        return 0;
    *old = m.protect;
    for (region_t *r = regions; r; r = r->next)
        if (r->base == m.base)
            r->protection = flags;
    return 1;
}

static unsigned used[2];

static void **tls_slot(unsigned index)
{
    if (index >= 64 || !(used[index / 32] & (1u << (index % 32)))) {
        SetLastError(87);
        return NULL;
    }
    char *teb;
    __asm__ volatile("movl %%fs:0x18, %0" : "=r"(teb));
    return (void **)(teb + 0xe10) + index;
}

static unsigned WINAPI TlsAlloc(void)
{
    for (unsigned i = 0; i < 64; i++) {
        unsigned bit = 1u << (i % 32);
        if (!(used[i / 32] & bit)) {
            used[i / 32] |= bit;
            *tls_slot(i) = NULL;
            return i;
        }
    }
    SetLastError(259);
    return ~0u;
}

static int WINAPI TlsFree(unsigned i)
{
    if (!tls_slot(i))
        return 0;
    used[i / 32] &= ~(1u << (i % 32));
    return 1;
}

static void *WINAPI TlsGetValue(unsigned i)
{
    void **slot = tls_slot(i);
    if (!slot)
        return NULL;
    SetLastError(0);
    return *slot;
}

static int WINAPI TlsSetValue(unsigned i, void *value)
{
    void **slot = tls_slot(i);
    if (!slot)
        return 0;
    *slot = value;
    return 1;
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol)
        return NULL;
    EXPORT(ExitProcess); EXPORT(GetCommandLineA); EXPORT(GetModuleHandleA);
    EXPORT(GetStdHandle); EXPORT(WriteFile); EXPORT(ReadFile); EXPORT(CreateFileA);
    EXPORT(CloseHandle); EXPORT(SetFilePointer); EXPORT(GetFileSize);
    EXPORT(GetProcessHeap); EXPORT(HeapAlloc); EXPORT(HeapReAlloc); EXPORT(HeapFree);
    EXPORT(VirtualAlloc); EXPORT(VirtualFree); EXPORT(GetLastError); EXPORT(SetLastError);
    EXPORT(GetTickCount); EXPORT(Sleep); EXPORT(GetVersion); EXPORT(GetCurrentProcessId);
    EXPORT(TlsAlloc); EXPORT(TlsGetValue); EXPORT(TlsSetValue); EXPORT(TlsFree);
    EXPORT(LoadLibraryA); EXPORT(GetProcAddress);
    EXPORT(GetModuleHandleW); EXPORT(GetModuleFileNameA); EXPORT(LoadLibraryW); EXPORT(FreeLibrary);
    EXPORT(GetACP); EXPORT(IsDBCSLeadByteEx); EXPORT(GetCommandLineW);
    EXPORT(MultiByteToWideChar); EXPORT(WideCharToMultiByte);
    EXPORT(CreateFileW); EXPORT(GetFileAttributesA); EXPORT(GetFileAttributesW);
    EXPORT(DeleteFileA); EXPORT(DeleteFileW); EXPORT(FlushFileBuffers);
    EXPORT(GetCurrentThreadId); EXPORT(GetCurrentProcess); EXPORT(GetSystemTimeAsFileTime);
    EXPORT(QueryPerformanceCounter); EXPORT(QueryPerformanceFrequency);
    EXPORT(InitializeCriticalSection); EXPORT(EnterCriticalSection);
    EXPORT(LeaveCriticalSection); EXPORT(DeleteCriticalSection);
    EXPORT(SetUnhandledExceptionFilter); EXPORT(VirtualQuery); EXPORT(VirtualProtect);
    EXPORT(FindResourceA); EXPORT_AS("FindResourceW", FindResourceA);
    EXPORT(SizeofResource); EXPORT(LoadResource); EXPORT(LockResource);
    return NULL;
}
