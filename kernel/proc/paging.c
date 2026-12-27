#include "internal.h"
#include <ciel/mm/memory.h>

bool process_stack_fault(uintptr_t address, uintptr_t sp)
{
    return proc_current && address >= USER_STACK_LOW && address < USER_STACK_TOP &&
           sp >= USER_STACK_LOW && sp <= USER_STACK_TOP && address >= sp - 64 &&
           user_space_map(&proc_current->space, ALIGN_DOWN(address, 4096u));
}

bool process_user_buffer(uintptr_t address, size_t length, bool writable)
{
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
    if (!code->file || code->pending || page < ALIGN_DOWN(code->address, PAGE_SIZE) ||
        page >= code->address + code->memsz)
        return;
    /* Leave the interrupt context. The BSP run loop services the read before
     * the next dispatch; this path must never call VFS or wait for a disk. */
    code->pending = page;
    proc_current->frame = *frame;
    proc_current->state = PROCESS_READY;
    arch_leave_user(0);
}

bool proc_page_in(process_t *p)
{
    elf_backing_t *code = &p->code;
    uintptr_t page = code->pending;
    uintptr_t start = MAX(page, code->address);
    uintptr_t end = MIN(page + PAGE_SIZE, code->address + code->filesz);
    if (!user_space_map(&p->space, page))
        return false;
    uint32_t entry = p->space.table[(page - USER_BASE) / PAGE_SIZE];
    uint8_t *frame = (void *)(entry & ~(PAGE_SIZE - 1));
    if (end > start && !fs_read_at(code->file, (uint64_t)code->offset + (start - code->address),
                                   frame + (start - page), end - start))
        return false;
    user_space_readonly(&p->space, page);
    code->pending = 0;
    if (page == ALIGN_DOWN(code->address, PAGE_SIZE))
        klog("[page] %s first text page from medium\n", p->executable);
    return true;
}

void process_reclaim_text(void)
{
    for (unsigned i = 0; i < PROCESS_MAX; i++) {
        process_t *p = &proc_table[i];
        if (p->state != PROCESS_BLOCKED || !p->code.file)
            continue;
        for (uintptr_t page = ALIGN_DOWN(p->code.address, PAGE_SIZE);
             page < p->code.address + p->code.memsz; page += PAGE_SIZE)
            user_space_unmap(&p->space, page);
    }
}
