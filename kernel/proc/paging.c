#include "internal.h"
#include <ciel/mm/memory.h>
#include <ciel/window_manager.h>

/* A single eager request can cross every scheduler watermark. Free only
 * disposable caches here: never unmap another live syscall argument. */
static void prepare_growth(unsigned bytes)
{
    if (bytes && pmm_free_bytes() < (uint64_t)bytes + 512 * 1024) {
        preview_reclaim();
        wm_reclaim_cache(bytes + 512 * 1024);
        dynlink_reclaim();
    }
}

/* Grow into unused space at the end of the executable region, never into
 * a mapped segment, a nonresident text page or the library allocator. */
uintptr_t process_arena(unsigned bytes)
{
    const uintptr_t base = USER_BASE + 0x100000u - CIEL_ARENA_MAX;
    process_t *p = proc_current;
    if (bytes > CIEL_ARENA_MAX)
        return 0;
    unsigned target = ALIGN_UP(bytes, PAGE_SIZE);
    unsigned old = p->arena_bytes;
    if (target > old)
        prepare_growth(target - old);
    while (p->arena_bytes < target) {
        uintptr_t page = base + p->arena_bytes;
        if ((p->code.file && page < p->code.address + p->code.memsz &&
             page + PAGE_SIZE > p->code.address) || !user_space_map(&p->space, page)) {
            target = old;
            bytes = 0;
            break;
        }
        p->arena_bytes += PAGE_SIZE;
    }
    while (p->arena_bytes > target) {
        p->arena_bytes -= PAGE_SIZE;
        user_space_unmap(&p->space, base + p->arena_bytes);
    }
    return bytes ? base : 0;
}

uintptr_t process_map(unsigned length, unsigned flags)
{
    if ((flags & CIEL_MAP_POPULATE) && length <= (proc_current->space.limit - proc_current->space.charged) * PAGE_SIZE &&
        length <= proc_current->space.budget - user_space_used(&proc_current->space))
        prepare_growth(length);
    return user_space_reserve(&proc_current->space, length, flags);
}

int process_mprotect(uintptr_t base, unsigned length, unsigned prot)
{
    return user_space_protect(&proc_current->space, base, length, prot) ? 0 : CIEL_ERR_INVALID;
}

int process_mapping_limit(unsigned kib)
{
    user_space_t *space = &proc_current->space;
    if (kib) {
        if (kib % 4 || kib / 4 > space->limit || kib / 4 < space->charged)
            return CIEL_ERR_INVALID;
        space->limit = kib / 4;
    }
    return space->limit * 4;
}

int process_memory_budget(unsigned total, unsigned graphics, ciel_budget_t *out)
{
    user_space_t *s = &proc_current->space;
    unsigned used = (user_space_used(s) + 1023) / 1024;
    unsigned gui = (s->graphics + 1023) / 1024;
    if ((total && (total % 4 || total > s->budget / 1024 || total < used)) ||
        (graphics && (graphics % 4 || graphics > s->graphics_limit / 1024 || graphics < gui)))
        return CIEL_ERR_INVALID;
    if (total)
        s->budget = total * 1024;
    if (graphics)
        s->graphics_limit = graphics * 1024;
    if (out)
        *out = (ciel_budget_t){s->budget / 1024, s->graphics_limit / 1024, used, gui};
    return 0;
}

size_t process_graphics_room(unsigned pid)
{
    process_t *p = proc_live(pid);
    if (!p)
        return 0;
    const user_space_t *s = &p->space;
    return MIN(s->budget - user_space_used(s), s->graphics_limit - s->graphics);
}

void process_graphics_update(unsigned pid, size_t bytes)
{
    process_t *p = proc_live(pid);
    if (p)
        p->space.graphics = bytes;
}

bool process_unmap(uintptr_t base, unsigned length)
{
    if (!length || base < USER_MAP_BASE || base >= USER_MAP_END ||
        (base & (PAGE_SIZE - 1)) || length > USER_MAP_END - base ||
        !proc_view_release(proc_current, base, ALIGN_UP(base + length, PAGE_SIZE)))
        return false;
    return user_space_release(&proc_current->space, base, length);
}

uintptr_t process_map_physical(void *phys_base, size_t bytes, bool writable)
{
    if (!proc_current || !phys_base || !bytes ||
        ((uintptr_t)phys_base & (PAGE_SIZE - 1)))
        return 0;
    size_t aligned = ALIGN_UP(bytes, PAGE_SIZE);
    unsigned pages = aligned / PAGE_SIZE;
    proc_current->space.limit += pages;
    uintptr_t va = user_space_reserve(&proc_current->space, aligned,
                                      writable ? CIEL_MAP_PRIVATE_WRITE : 0);
    if (!va) {
        proc_current->space.limit -= pages;
        return 0;
    }
    for (size_t off = 0; off < aligned; off += PAGE_SIZE)
        user_space_fill(&proc_current->space, va + off,
                        (uint8_t *)phys_base + off, true, false);
    return va;
}

void process_unmap_physical(uint32_t pid, uintptr_t va, size_t bytes)
{
    if (!va || !bytes)
        return;
    process_t *p = proc_current && proc_current->pid == pid ? proc_current : proc_live(pid);
    if (!p) {
        for (unsigned i = 0; i < proc_slots; i++)
            if (proc_table[i]->pid == pid) {
                p = proc_table[i];
                break;
            }
    }
    if (!p || !p->space.directory)
        return;
    size_t aligned = ALIGN_UP(bytes, PAGE_SIZE);
    unsigned pages = aligned / PAGE_SIZE;
    user_space_release(&p->space, va, aligned);
    if (p->space.limit >= pages)
        p->space.limit -= pages;
}

bool process_data_fault(uintptr_t address, uintptr_t sp, bool write)
{
    if (proc_current && address >= USER_MAP_BASE)
        return user_space_touch(&proc_current->space, address, write);
    return proc_current && address >= USER_STACK_LOW && address < USER_STACK_TOP &&
           sp >= USER_STACK_LOW && sp <= USER_STACK_TOP && address >= sp - 64 &&
           user_space_map(&proc_current->space, ALIGN_DOWN(address, 4096u));
}

bool process_user_buffer(uintptr_t address, size_t length, bool writable)
{
    if (proc_current && address >= USER_MAP_BASE && address < USER_MAP_END) {
        if (length > USER_MAP_END - address)
            return false;
        for (uintptr_t p = ALIGN_DOWN(address, PAGE_SIZE); p < address + length; p += PAGE_SIZE)
            if (!user_space_touch(&proc_current->space, p, writable) &&
                !(user_space_waiting(&proc_current->space, p, writable) &&
                  proc_view_fill(proc_current, p, writable)))
                return false;
        return true;
    }
    if (!proc_current || address < USER_BASE || address >= USER_REGION_END ||
        length > USER_REGION_END - address)
        return false;
    uintptr_t end = address + length;
    for (uintptr_t page = address & ~0xfffu; page < end; page += 4096) {
        size_t index = (page - USER_BASE) / 4096;
        if ((proc_current->space.table[index] & (writable ? 0x7u : 0x5u)) !=
            (writable ? 0x7u : 0x5u))
            return false;
    }
    return true;
}

void process_text_fault(regs_t *frame, uintptr_t address)
{
    elf_backing_t *code = &proc_current->code;
    uintptr_t page = ALIGN_DOWN(address, PAGE_SIZE);
    if (code->pending)
        return;
    if (page >= USER_MAP_BASE) {
        if (!user_space_waiting(&proc_current->space, page, frame->err_code & 2))
            return;
    } else if (!code->file || (frame->err_code & 2) || page < ALIGN_DOWN(code->address, PAGE_SIZE) ||
               page >= code->address + code->memsz)
        return;
    /* Leave the interrupt context. The BSP run loop services the read before
     * the next dispatch; this path must never call VFS or wait for a disk. */
    code->pending = page;
    proc_current->frame = *frame;
    proc_current->state = PROCESS_READY;
    arch_leave_user(0);
}

static bool read_text(process_t *p, uintptr_t page)
{
    uint32_t begin = arch_cycle_sample();
    elf_backing_t *code = &p->code;
    uintptr_t start = MAX(page, code->address);
    uintptr_t end = MIN(page + PAGE_SIZE, code->address + code->filesz);
    if (!user_space_map(&p->space, page))
        return false;
    uint32_t entry = p->space.table[(page - USER_BASE) / PAGE_SIZE];
    uint8_t *frame = (void *)(entry & ~(PAGE_SIZE - 1));
    if (end > start && !fs_read_at(code->file, (uint64_t)code->offset + (start - code->address),
                                   frame + (start - page), end - start)) {
        user_space_unmap(&p->space, page);
        return false;
    }
    user_space_readonly(&p->space, page);
    load_stats.page_cycles += arch_cycle_sample() - begin;
    load_stats.pages++;
    if (page == ALIGN_DOWN(code->address, PAGE_SIZE))
        klog("[page] %s first text page from medium\n", p->executable);
    return true;
}

bool proc_page_in(process_t *p)
{
    uintptr_t page = p->code.pending;
    if (page >= USER_MAP_BASE) {
        p->code.pending = 0;
        return proc_view_fill(p, page, p->frame.err_code & 2);
    }
    if (!read_text(p, page))
        return false;
    p->code.pending = 0;
    /* Only speculate after adjacent pages have actually been touched. */
    uintptr_t next = page + PAGE_SIZE;
    if (page > ALIGN_DOWN(p->code.address, PAGE_SIZE) &&
        next < p->code.address + p->code.filesz &&
        (p->space.table[(page - USER_BASE) / PAGE_SIZE - 1] & 1))
        p->read_ahead = next;
    return true;
}

/* One best-effort page per BSP pass after rendering. No queued file
 * pointers: process teardown and reclamation invalidate the hint. */
void process_prefetch_text(void)
{
    if (pmm_free_bytes() < 2 * 1024 * 1024)
        return;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        uintptr_t page = p->read_ahead;
        p->read_ahead = 0;
        if (!page || !p->code.file || p->state != PROCESS_READY ||
            p->stopped || p->held || p->code.pending ||
            (p->space.table[(page - USER_BASE) / PAGE_SIZE] & 1))
            continue;
        read_text(p, page);
        break;
    }
}

void process_reclaim_text(void)
{
    proc_cache_reclaim();
    /* Recheck after idle library eviction. Keep blocked tasks' return
     * instructions hot unless we are also reclaiming the block cache. */
    uint64_t available = pmm_free_bytes();
    if (available >= 512 * 1024)
        return;
    static unsigned next;
    for (unsigned i = 0; i < proc_slots; i++) {
        if (next >= proc_slots)
            next = 0;
        process_t *p = proc_table[next++];
        if (p->state != PROCESS_BLOCKED && p->state != PROCESS_READY)
            continue;
#ifndef CIEL_ZRAM
        if (!p->views)
            continue;
#endif
        if (p->space.directory) {
            user_space_reclaim(&p->space, &p->reclaim_cursor);
            break;
        }
    }
    available = pmm_free_bytes();
    if (available >= 512 * 1024)
        return;
    unsigned need = (512 * 1024 - available) / PAGE_SIZE;
    for (unsigned i = 0; i < proc_slots; i++) {
        process_t *p = proc_table[i];
        if (p->state != PROCESS_BLOCKED || !p->code.file)
            continue;
        p->read_ahead = 0;
        for (uintptr_t page = ALIGN_DOWN(p->code.address, PAGE_SIZE);
             page < p->code.address + p->code.memsz; page += PAGE_SIZE) {
            if (!(p->space.table[(page - USER_BASE) / PAGE_SIZE] & 1) ||
                (available >= 128 * 1024 && page == ALIGN_DOWN(p->frame.eip, PAGE_SIZE)))
                continue;
            user_space_unmap(&p->space, page);
            available += PAGE_SIZE;
            if (!--need)
                return;
        }
    }
}
