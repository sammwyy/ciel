/* i386 user address space. The kernel remains supervisor-only identity mapped. */
#ifndef CIEL_USER_VM_H
#define CIEL_USER_VM_H

#include <ciel/types.h>
#include <ciel/mm/memory.h>
#include <uapi/ciel/tls.h>
#include <uapi/ciel/session.h>

#define USER_BASE       0x40000000u
#define USER_REGION_END 0x40400000u
#define USER_MAP_BASE   USER_REGION_END
#define USER_MAP_END    0x44400000u
#define USER_STACK_TOP  USER_REGION_END
#define USER_STACK_LOW  (USER_STACK_TOP - 16 * 4096u)
#define USER_TLS_BASE   (USER_STACK_LOW - 2 * 4096u)
#define USER_TLS_TOP    (USER_TLS_BASE + 4096u - CIEL_TLS_TCB_BYTES)
#define USER_TLS_LIMIT  (USER_TLS_TOP - USER_TLS_BASE)
#define USER_SHARED_WINDOW (1024u * 1024u)
#define USER_SHARED_BASE (USER_TLS_BASE - USER_SHARED_WINDOW)

typedef struct {
    uint32_t *directory;
    uint32_t *table;
    uint16_t charged, limit;
    /* Non-mmap user pages, page tables and the process kernel stack. */
    uint16_t fixed_pages;
    uint32_t budget, graphics, graphics_limit; /* bytes */
} user_space_t;

static inline unsigned user_space_used(const user_space_t *space)
{
    return (space->fixed_pages + space->charged) * PAGE_SIZE + space->graphics;
}

static inline bool user_space_has_page(const user_space_t *space)
{
    return user_space_used(space) + PAGE_SIZE <= space->budget;
}

bool user_space_init(user_space_t *space);
bool user_space_map(user_space_t *space, uintptr_t address);
uintptr_t user_space_reserve(user_space_t *space, size_t bytes, unsigned flags);
bool user_space_release(user_space_t *space, uintptr_t base, size_t bytes);
bool user_space_protect(user_space_t *space, uintptr_t base, size_t bytes, unsigned prot);
bool user_space_touch(user_space_t *space, uintptr_t address, bool write);
bool user_space_back(user_space_t *space, uintptr_t base, size_t bytes, bool write);
bool user_space_waiting(user_space_t *space, uintptr_t address, bool write);
bool user_space_cow(user_space_t *space, uintptr_t page);
void user_space_fill(user_space_t *space, uintptr_t address, void *frame, bool shared, bool cow);
enum { VM_ACCESSED = 1, VM_DIRTY = 2, VM_EVICT = 4 };
unsigned user_space_sample(user_space_t *space, uintptr_t page, unsigned clear);
void user_space_reclaim(user_space_t *space, unsigned *cursor);
/* The owning library or region must pin the frame until unmap. */
bool user_space_map_shared(user_space_t *space, uintptr_t address, void *frame, bool writable);
void user_space_unmap(user_space_t *space, uintptr_t address);
void user_space_readonly(user_space_t *space, uintptr_t address);
void user_space_activate(const user_space_t *space);
void user_space_kernel(void);
void user_space_destroy(user_space_t *space);
/* Number of present user pages, shared mappings included. */
size_t user_space_pages(const user_space_t *space);
size_t user_space_shared_pages(const user_space_t *space);
size_t user_space_pagetable_pages(const user_space_t *space);

#endif /* CIEL_USER_VM_H */
