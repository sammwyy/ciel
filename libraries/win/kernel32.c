#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "bridge.h"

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
    int fd = open(path, mode, 0666);
    if (fd < 0) {
        file_error();
        return ~0u;
    }
    return fd + 1;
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
    unsigned size;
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
    return NULL;
}
