#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ciel/file.h>
#include "internal.h"

static void *reserve(size_t bytes, unsigned flags)
{
    void *address = (void *)invoke(CIEL_SYS_MAP, bytes, flags, 0);
    if (address)
        return address;
    errno = bytes ? ENOMEM : EINVAL;
    return MAP_FAILED;
}

void *mmap(void *hint, size_t length, int prot, int flags, int fd, off_t offset)
{
    (void)hint;
    if (!length || offset < 0 || (offset & 4095)) {
        errno = EINVAL;
        return MAP_FAILED;
    }
    if (prot == PROT_NONE && flags == (MAP_PRIVATE | MAP_ANONYMOUS) && fd == -1 && !offset)
        return reserve(length, CIEL_MAP_NO_ACCESS);
    if (prot != PROT_READ && prot != (PROT_READ | PROT_WRITE)) {
        errno = ENOTSUP;
        return MAP_FAILED;
    }
    int populate = flags & MAP_POPULATE;
    flags &= ~MAP_POPULATE;
    if (flags == MAP_PRIVATE || flags == MAP_SHARED) {
        ciel_view_t view = {offset, length, (prot & PROT_WRITE ? CIEL_VIEW_WRITE : 0) |
                                           (populate ? CIEL_VIEW_POPULATE : 0) |
                                           (flags == MAP_SHARED ? CIEL_VIEW_SHARED : 0)};
        int rc = __result(invoke(CIEL_SYS_FILE_MAP, fd, (uintptr_t)&view, 0));
        return rc < 0 ? MAP_FAILED : (void *)rc;
    }
    if (flags != (MAP_PRIVATE | MAP_ANONYMOUS) || fd != -1 || offset) {
        errno = ENOTSUP;
        return MAP_FAILED;
    }
    return reserve(length, (prot & PROT_WRITE ? CIEL_MAP_PRIVATE_WRITE : 0) |
                           (populate ? CIEL_MAP_POPULATE : 0));
}

int shm_open(const char *name, int flags, mode_t mode)
{
    (void)mode;
    return __result(invoke(CIEL_SYS_SHM_OPEN, (uintptr_t)name, flags, 0));
}

int shm_unlink(const char *name)
{
    return __result(invoke(CIEL_SYS_SHM_UNLINK, (uintptr_t)name, 0, 0));
}

int msync(void *base, size_t length, int flags)
{
    return __result(invoke(CIEL_SYS_MSYNC, (uintptr_t)base, length, flags));
}

int mprotect(void *base, size_t length, int prot)
{
    return __result(invoke(CIEL_SYS_MPROTECT, (uintptr_t)base, length, prot));
}

int munmap(void *base, size_t length)
{
    if (!invoke(CIEL_SYS_UNMAP, (uintptr_t)base, length, 0))
        return 0;
    errno = EINVAL;
    return -1;
}

/* Blocks form a chain within each independent mapping. Only free blocks
 * participate in the search list, whose links live in their unused payload. */
typedef struct block {
    struct block *prev, *next;
    size_t size, used;
} block_t;

typedef struct link {
    struct link *next, **owner;
} link_t;

static link_t *available;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

static void insert(block_t *b)
{
    link_t *node = (void *)(b + 1);
    node->owner = &available;
    node->next = available;
    if (available)
        available->owner = &node->next;
    available = node;
    b->used = 0;
}

static void remove_free(block_t *b)
{
    link_t *node = (void *)(b + 1);
    *node->owner = node->next;
    if (node->next)
        node->next->owner = node->owner;
}

static void join(block_t *b)
{
    block_t *right = b->next;
    remove_free(right);
    b->size += sizeof(*right) + right->size;
    b->next = right->next;
    if (b->next)
        b->next->prev = b;
}

static void split(block_t *b, size_t want)
{
    if (b->size - want < sizeof(block_t) + 16)
        return;
    block_t *tail = (void *)((char *)(b + 1) + want);
    *tail = (block_t){b, b->next, b->size - want - sizeof(*b), 0};
    if (tail->next) {
        tail->next->prev = tail;
        if (!tail->next->used)
            join(tail);
    }
    b->next = tail;
    b->size = want;
    insert(tail);
}

static void *allocate_locked(size_t alignment, size_t size)
{
    if (!size)
        size = 1;
    if (alignment < 16)
        alignment = 16;
    if (size > PTRDIFF_MAX || alignment > PTRDIFF_MAX ||
        size + alignment > PTRDIFF_MAX - 4096u) {
        errno = ENOMEM;
        return NULL;
    }
    size_t want = (size + 15) & ~15u;
    block_t *b = NULL;
    for (link_t *it = available; it; it = it->next) {
        block_t *candidate = (block_t *)it - 1;
        if (candidate->size >= want && !((uintptr_t)it & (alignment - 1))) {
            b = candidate;
            remove_free(b);
            break;
        }
    }
    if (!b) {
        size_t front = alignment > 16 ? alignment + sizeof(*b) + 16 : 0;
        size_t bytes = (sizeof(*b) + want + front + 4095) & ~4095u;
        b = reserve(bytes, CIEL_MAP_PRIVATE_WRITE | CIEL_MAP_POPULATE);
        if (b == MAP_FAILED)
            return NULL;
        *b = (block_t){NULL, NULL, bytes - sizeof(*b), 0};
        if (front) {
            uintptr_t addr = ((uintptr_t)b + 2 * sizeof(*b) + 16 + alignment - 1) &
                             ~(alignment - 1);
            split(b, addr - (uintptr_t)(b + 2));
            insert(b);
            b = b->next;
            remove_free(b);
        }
    }
    split(b, want);
    b->used = size;
    return b + 1;
}

static void *allocate(size_t alignment, size_t size)
{
    pthread_mutex_lock(&lock);
    void *p = allocate_locked(alignment, size);
    pthread_mutex_unlock(&lock);
    return p;
}

size_t malloc_usable_size(void *ptr)
{
    return ptr ? ((block_t *)ptr)[-1].size : 0;
}

void *malloc(size_t size)
{
    return allocate(16, size);
}

void *calloc(size_t count, size_t size)
{
    if (__builtin_mul_overflow(count, size, &size)) {
        errno = ENOMEM;
        return NULL;
    }
    void *p = malloc(size);
    return p ? memset(p, 0, size) : NULL;
}

void free(void *ptr)
{
    if (!ptr)
        return;
    pthread_mutex_lock(&lock);
    block_t *b = (block_t *)ptr - 1;
    if (b->next && !b->next->used)
        join(b);
    if (b->prev && !b->prev->used) {
        insert(b);
        b = b->prev;
        join(b);
        remove_free(b);
    }
    if (!b->prev && !b->next)
        munmap(b, b->size + sizeof(*b));
    else
        insert(b);
    pthread_mutex_unlock(&lock);
}

void *realloc(void *ptr, size_t size)
{
    if (!ptr)
        return malloc(size);
    if (!size) {
        free(ptr);
        return NULL;
    }
    block_t *b = (block_t *)ptr - 1;
    pthread_mutex_lock(&lock);
    if (size > b->size && b->next && !b->next->used &&
        size <= b->size + sizeof(*b) + b->next->size)
        join(b);
    if (size <= b->size) {
        split(b, (size + 15) & ~15u);
        b->used = size;
        pthread_mutex_unlock(&lock);
        return ptr;
    }
    pthread_mutex_unlock(&lock);
    void *p = malloc(size);
    if (p) {
        /* The caller may have filled all bytes reported by malloc_usable_size. */
        memcpy(p, ptr, b->size);
        free(ptr);
    }
    return p;
}

int posix_memalign(void **out, size_t alignment, size_t size)
{
    if (alignment < sizeof(void *) || (alignment & (alignment - 1)))
        return EINVAL;
    int saved = errno;
    void *p = allocate(alignment, size);
    errno = saved;
    if (!p)
        return ENOMEM;
    *out = p;
    return 0;
}

void *aligned_alloc(size_t alignment, size_t size)
{
    if (!alignment || (alignment & (alignment - 1)) || size % alignment) {
        errno = EINVAL;
        return NULL;
    }
    return allocate(alignment, size);
}
