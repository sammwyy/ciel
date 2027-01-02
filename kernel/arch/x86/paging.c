/* Identity-mapped paging.
 *
 * Every virtual address maps to the identical physical address, so nothing
 * outside this file changes: pmm_alloc_frame() results, heap pointers, DMA
 * buffers and MMIO BARs (the framebuffer, PCI device registers) all keep
 * meaning exactly what they meant before paging was turned on.
 *
 * Start with 4 MiB pages (CR4.PSE). Split individual regions at boot for
 * module permissions and framebuffer cache policy.
 */

#include <arch/io.h>
#include <arch/platform.h>
#include <ciel/kernel.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/compress.h>
#include <ciel/lib/string.h>
#include <ciel/mm/user_vm.h>
#include <uapi/ciel/syscall.h>

#define PDE_PRESENT   (1u << 0)
#define PDE_WRITABLE  (1u << 1)
#define PDE_USER      (1u << 2)
#define PDE_PAGE_SIZE (1u << 7) /* PS: this entry maps a 4 MiB page directly */
#define PTE_SHARED    (1u << 9)
#define PTE_GUARD     (1u << 10)
#define PTE_BACKED    (1u << 11)
#define PTE_COW       (PTE_GUARD | PTE_BACKED | PTE_SHARED | PDE_PRESENT)
#define USER_PDE_INDEX (USER_BASE >> 22)

/* Must be page (4 KiB) aligned - this address is loaded straight into CR3. */
static uint32_t page_directory[1024] __attribute__((aligned(4096)));
static uint32_t kernel_pt_pages;

/* CR0/CR3/CR4 are per-CPU control registers, so every core - the boot
 * processor and every SMP application processor - must run this on itself;
 * only the table contents (built once, by paging_init()) are shared. */
void paging_activate(void)
{
    uint32_t cr4;
    __asm__ volatile("movl %%cr4, %0" : "=r"(cr4));
    cr4 |= (1u << 4); /* PSE: 4 MiB pages */
    __asm__ volatile("movl %0, %%cr4" : : "r"(cr4));

    __asm__ volatile("movl %0, %%cr3" : : "r"(page_directory));

    uint32_t cr0;
    __asm__ volatile("movl %%cr0, %0" : "=r"(cr0));
    cr0 |= (1u << 31) | (1u << 16); /* PG: enable paging, WP: honour RO pages */
    __asm__ volatile("movl %0, %%cr0" : : "r"(cr0));
}

void paging_init(void)
{
    for (uint32_t i = 0; i < 1024; i++)
        page_directory[i] = (i << 22) | PDE_PRESENT | PDE_WRITABLE |
                            PDE_PAGE_SIZE;
    paging_activate();
}

/* Called once after firmware framebuffer validation, before SMP and user
 * address spaces. Never apply WC to a neighboring register or RAM page. */
bool paging_framebuffer_wc(const boot_framebuffer_t *mode)
{
    if (!mode || !arch_wc_available() || (mode->address & (PAGE_SIZE - 1)))
        return false;
    uint32_t first = mode->address >> 12;
    uint32_t end = first + (mode->pitch * mode->height) / PAGE_SIZE;
    uint32_t start_dir = first >> 10, end_dir = (end + 1023) >> 10;
    if (end <= first || end_dir > 1024 ||
        (start_dir < (USER_MAP_END >> 22) && end_dir > USER_PDE_INDEX))
        return false;
    for (unsigned i = start_dir; i < end_dir; i++)
        if (!(page_directory[i] & PDE_PAGE_SIZE))
            return false;
    uint32_t *tables = pmm_alloc_contig(end_dir - start_dir);
    if (!tables)
        return false;
    kernel_pt_pages += end_dir - start_dir;
    for (unsigned p = start_dir << 10; p < end_dir << 10; p++) {
        uint32_t pat = p >= first && p < end ? 1u << 7 : 0;
        tables[p - (start_dir << 10)] = (p << 12) | PDE_PRESENT | PDE_WRITABLE | pat;
    }
    bool saved = irq_save();
    __asm__ volatile("wbinvd" ::: "memory");
    for (unsigned i = start_dir; i < end_dir; i++)
        page_directory[i] = (uintptr_t)(tables + (i - start_dir) * 1024) |
                            PDE_PRESENT | PDE_WRITABLE;
    __asm__ volatile("mov %0,%%cr3" :: "r"(page_directory) : "memory");
    irq_restore(saved);
    return true;
}

/* Boot-only, before creating any user page directories. */
bool paging_module_permissions(uintptr_t page, bool writable)
{
    unsigned index = page >> 22;
    uint32_t pde = page_directory[index];
    if (pde & PDE_PAGE_SIZE) {
        if (writable)
            return true;
        uint32_t *table = pmm_alloc_frame();
        if (!table)
            return false;
        kernel_pt_pages++;
        for (unsigned i = 0; i < 1024; i++)
            table[i] = (index << 22) | (i << 12) | PDE_PRESENT | PDE_WRITABLE;
        page_directory[index] = (uintptr_t)table | PDE_PRESENT | PDE_WRITABLE;
    }
    uint32_t *table = (void *)(page_directory[index] & ~4095u);
    table[(page >> 12) & 1023] = page | PDE_PRESENT | (writable ? PDE_WRITABLE : 0);
    __asm__ volatile("invlpg (%0)" : : "r"(page) : "memory");
    return true;
}

bool user_space_init(user_space_t *space)
{
    space->charged = 0;
    space->limit = MIN((USER_MAP_END - USER_MAP_BASE) / PAGE_SIZE,
                       (pmm_total_bytes() / PAGE_SIZE) * 3 / 4);
    space->fixed_pages = 2; /* directory and first table */
    space->budget = MIN(128u * 1024 * 1024, (pmm_total_bytes() / PAGE_SIZE) * 3 / 4 * PAGE_SIZE);
    space->graphics_limit = MIN(64u * 1024 * 1024, pmm_total_bytes() / (2 * PAGE_SIZE) * PAGE_SIZE);
    space->graphics = 0;
    space->directory = pmm_alloc_frame();
    if (!space->directory)
        return false;
    space->table = pmm_alloc_frame();
    if (!space->table) {
        pmm_free_frame(space->directory);
        space->directory = NULL;
        return false;
    }
    memcpy(space->directory, page_directory, PAGE_SIZE);
    memset(space->directory + (USER_MAP_BASE >> 22), 0,
           ((USER_MAP_END - USER_MAP_BASE) >> 22) * sizeof(uint32_t));
    memset(space->table, 0, PAGE_SIZE);
    space->directory[USER_PDE_INDEX] = (uint32_t)(uintptr_t)space->table |
                                      PDE_PRESENT | PDE_WRITABLE | PDE_USER;
    return true;
}

bool user_space_map(user_space_t *space, uintptr_t address)
{
    if (address < USER_BASE || address >= USER_REGION_END ||
        (address & (PAGE_SIZE - 1)))
        return false;
    size_t index = (address - USER_BASE) / PAGE_SIZE;
    if ((space->table[index] & PDE_PRESENT) || !user_space_has_page(space) ||
        pmm_free_bytes() < 128 * 1024)
        return false;
    void *frame = pmm_alloc_frame();
    if (!frame)
        return false;
    memset(frame, 0, PAGE_SIZE);
    space->table[index] = (uint32_t)(uintptr_t)frame |
                          PDE_PRESENT | PDE_WRITABLE | PDE_USER;
    space->fixed_pages++;
    __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
    return true;
}

bool user_space_map_shared(user_space_t *space, uintptr_t address, void *frame, bool writable)
{
    if ((writable && (address < USER_SHARED_BASE || address >= USER_TLS_BASE)) ||
        !frame || ((uintptr_t)frame & (PAGE_SIZE - 1)) ||
        address < USER_BASE || address >= USER_REGION_END ||
        (address & (PAGE_SIZE - 1)))
        return false;
    size_t index = (address - USER_BASE) / PAGE_SIZE;
    if ((space->table[index] & PDE_PRESENT) || !user_space_has_page(space))
        return false;
    space->table[index] = (uint32_t)(uintptr_t)frame |
                          PDE_PRESENT | PDE_USER | PTE_SHARED | (writable ? PDE_WRITABLE : 0);
    space->fixed_pages++;
    __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
    return true;
}

void user_space_unmap(user_space_t *space, uintptr_t address)
{
    if (address < USER_BASE || address >= USER_REGION_END ||
        (address & (PAGE_SIZE - 1)))
        return;
    size_t index = (address - USER_BASE) / PAGE_SIZE;
    uint32_t entry = space->table[index];
    if (!(entry & PDE_PRESENT))
        return;
    space->table[index] = 0;
    space->fixed_pages--;
    __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
    if (!(entry & PTE_SHARED))
        pmm_free_frame((void *)(uintptr_t)(entry & ~0xfffu));
}

void user_space_readonly(user_space_t *space, uintptr_t address)
{
    size_t index = (address - USER_BASE) / PAGE_SIZE;
    space->table[index] &= ~PDE_WRITABLE;
    __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
}

/* Private mappings use a separate set of page tables. A non-present user
 * entry reserves a zero page; no data frame is required until first use. */
static uint32_t *private_table(const user_space_t *space, uintptr_t address)
{
    return (void *)(space->directory[address >> 22] & ~(PAGE_SIZE - 1));
}

bool user_space_back(user_space_t *space, uintptr_t base, size_t bytes, bool write)
{
    if (!base)
        return false;
    for (uintptr_t p = base; p < base + bytes; p += PAGE_SIZE)
        private_table(space, p)[(p >> 12) & 1023] = PDE_USER | PTE_BACKED | (write ? PDE_WRITABLE : 0);
    return true;
}

bool user_space_waiting(user_space_t *space, uintptr_t address, bool write)
{
    if (address < USER_MAP_BASE || address >= USER_MAP_END)
        return false;
    uint32_t *table = private_table(space, address);
    uint32_t entry = table ? table[(address >> 12) & 1023] : 0;
    return ((entry & (PTE_BACKED | PDE_PRESENT)) == PTE_BACKED &&
            (!write || (entry & PDE_WRITABLE))) || (write && (entry & PTE_COW) == PTE_COW);
}

bool user_space_cow(user_space_t *space, uintptr_t page)
{
    return (private_table(space, page)[(page >> 12) & 1023] & PTE_COW) == PTE_COW;
}

void user_space_fill(user_space_t *space, uintptr_t address, void *frame, bool shared, bool cow)
{
    uint32_t *pte = &private_table(space, address)[(address >> 12) & 1023];
    if (cow && (*pte & PDE_WRITABLE))
        *pte = (*pte & ~PDE_WRITABLE) | PTE_GUARD;
    *pte |= (uintptr_t)frame | PDE_PRESENT | (shared ? PTE_SHARED : 0);
    space->charged++;
    __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
}

/* Only the BSP runs userspace. CR3 reloads discard non-current translations. */
unsigned user_space_sample(user_space_t *space, uintptr_t page, unsigned clear)
{
    uint32_t *pte = &private_table(space, page)[(page >> 12) & 1023];
    uint32_t old = *pte;
    unsigned flags = (old >> 5) & (VM_ACCESSED | VM_DIRTY);
    if (clear & VM_EVICT) {
        *pte = (old & (PDE_USER | PDE_WRITABLE)) | PTE_BACKED |
               ((old & PTE_COW) == PTE_COW ? PDE_WRITABLE : 0);
        space->charged--;
    } else
        *pte = old & ~(clear << 5);
    if (old != *pte)
        __asm__ volatile("invlpg (%0)" : : "r"(page) : "memory");
    return flags;
}

/* Clock across allocated mapping tables only. A dirty private file page is
 * no longer reconstructible; never clear its hardware dirty bit. */
void user_space_reclaim(user_space_t *space, unsigned *cursor)
{
#ifdef CIEL_ZRAM
    bool compress = pmm_free_bytes() < 384 * 1024;
#endif
    unsigned skip = (USER_MAP_END - USER_MAP_BASE) >> 22;
    for (unsigned budget = 256; budget && skip;) {
        uintptr_t page = USER_MAP_BASE + *cursor * PAGE_SIZE;
        uint32_t *table = private_table(space, page);
        unsigned index = *cursor & 1023;
        *cursor += table ? 1 : 1024 - index;
        if (*cursor == (USER_MAP_END - USER_MAP_BASE) / PAGE_SIZE) {
            *cursor = 0;
            if (!table)
                return;
        }
        if (!table) {
            skip--;
            continue;
        }
        budget--;
        uint32_t entry = table[index];
        if ((entry & (PDE_PRESENT | PTE_SHARED | PTE_GUARD)) != PDE_PRESENT)
            continue;
        if (entry & PTE_BACKED) {
            if (entry & (1u << 6))
                continue;
        } else {
#ifdef CIEL_ZRAM
            if (!compress ||
                (user_space_sample(space, page, VM_ACCESSED) & VM_ACCESSED))
                continue;
            uintptr_t token = compressed_store((void *)(entry & ~(PAGE_SIZE - 1)));
            if (token) {
                /* A nonpresent PTE_SHARED encodes a pool reference, never a
                 * mapping. Bits 3 and 4 are ignored by hardware here. */
                table[index] = (token & ~3u) | ((token & 3) << 3) | PTE_SHARED |
                               (entry & (PDE_USER | PDE_WRITABLE));
                __asm__ volatile("invlpg (%0)" : : "r"(page) : "memory");
            } else
                table[index] |= PTE_GUARD; /* Skip poor candidates on subsequent scans. */
            return;
#else
            continue;
#endif
        }
        if (user_space_sample(space, page, VM_ACCESSED) & VM_ACCESSED)
            continue;
        user_space_sample(space, page, VM_EVICT);
        pmm_free_frame((void *)(entry & ~(PAGE_SIZE - 1)));
        return;
    }
}

#ifdef CIEL_ZRAM
static uintptr_t compressed_token(uint32_t entry)
{
    return (entry & ~(PAGE_SIZE - 1)) | ((entry >> 3) & 3);
}
#endif

bool user_space_touch(user_space_t *space, uintptr_t address, bool write)
{
    if (address < USER_MAP_BASE || address >= USER_MAP_END)
        return false;
    uint32_t *table = private_table(space, address);
    if (!table)
        return false;
    uint32_t *pte = &table[(address >> 12) & 1023];
    if (!(*pte & PDE_USER) || (write && !(*pte & PDE_WRITABLE)))
        return false;
    if (!(*pte & PDE_PRESENT)) {
        if ((*pte & PTE_BACKED) || (!(*pte & PTE_SHARED) &&
            (space->charged >= space->limit || !user_space_has_page(space) ||
             pmm_free_bytes() < 128 * 1024)))
            return false;
        void *frame = pmm_alloc_frame();
        if (!frame)
            return false;
#ifdef CIEL_ZRAM
        if (*pte & PTE_SHARED) {
            compressed_load(compressed_token(*pte), frame);
            *pte &= PDE_USER | PDE_WRITABLE;
        } else
#endif
        {
            memset(frame, 0, PAGE_SIZE);
            space->charged++;
        }
        *pte |= (uintptr_t)frame | PDE_PRESENT;
        __asm__ volatile("invlpg (%0)" : : "r"(address) : "memory");
    }
    return true;
}

bool user_space_protect(user_space_t *space, uintptr_t base, size_t bytes, unsigned prot)
{
    if (!bytes || base < USER_MAP_BASE || base >= USER_MAP_END ||
        (base & (PAGE_SIZE - 1)) || bytes > USER_MAP_END - base ||
        (prot != CIEL_PROT_NONE && prot != CIEL_PROT_READ &&
         prot != (CIEL_PROT_READ | CIEL_PROT_WRITE)))
        return false;
    /* Validate the entire range first. Never upgrade file, COW or shared
     * frames. Nonpresent PTE_SHARED tokens are compressed private data. */
    for (uintptr_t p = base; p < base + bytes; p += PAGE_SIZE) {
        uint32_t *table = private_table(space, p);
        uint32_t entry = table ? table[(p >> 12) & 1023] : 0;
        if (!entry || (entry & PTE_BACKED) ||
            (entry & (PDE_PRESENT | PTE_SHARED)) == (PDE_PRESENT | PTE_SHARED))
            return false;
    }
    unsigned access = prot ? PDE_USER | (prot & CIEL_PROT_WRITE ? PDE_WRITABLE : 0) : 0;
    for (uintptr_t p = base; p < base + bytes; p += PAGE_SIZE) {
        uint32_t *pte = &private_table(space, p)[(p >> 12) & 1023];
        *pte = (*pte & ~(PDE_USER | PDE_WRITABLE)) | access;
        if (!*pte)
            *pte = PTE_GUARD;
        __asm__ volatile("invlpg (%0)" : : "r"(p) : "memory");
    }
    return true;
}

bool user_space_release(user_space_t *space, uintptr_t base, size_t bytes)
{
    if (!bytes || base < USER_MAP_BASE || base >= USER_MAP_END ||
        (base & (PAGE_SIZE - 1)) || bytes > USER_MAP_END - base)
        return false;
    uintptr_t end = ALIGN_UP(base + bytes, PAGE_SIZE);
    for (uintptr_t page = base; page < end;) {
        uintptr_t next = MIN(end, ALIGN_DOWN(page, 1u << 22) + (1u << 22));
        uint32_t *table = private_table(space, page);
        if (!table) {
            page = next;
            continue;
        }
        unsigned index = page >> 22;
        for (; page < next; page += PAGE_SIZE) {
            uint32_t *pte = &table[(page >> 12) & 1023];
            uint32_t entry = *pte;
            *pte = 0;
            if (entry & PDE_PRESENT) {
                space->charged--;
                __asm__ volatile("invlpg (%0)" : : "r"(page) : "memory");
                if (!(entry & PTE_SHARED))
                    pmm_free_frame((void *)(entry & ~(PAGE_SIZE - 1)));
            }
#ifdef CIEL_ZRAM
            else if (entry & PTE_SHARED) {
                space->charged--;
                compressed_drop(compressed_token(entry));
            }
#endif
        }
        unsigned i = 0;
        while (i < 1024 && !table[i])
            i++;
        if (i == 1024) {
            space->directory[index] = 0;
            space->fixed_pages--;
            pmm_free_frame(table);
        }
    }
    return true;
}

uintptr_t user_space_reserve(user_space_t *space, size_t bytes, unsigned flags)
{
    if (!bytes || bytes > USER_MAP_END - USER_MAP_BASE ||
        flags & ~(CIEL_MAP_PRIVATE_WRITE | CIEL_MAP_POPULATE | CIEL_MAP_STACK_GUARD | CIEL_MAP_NO_ACCESS) ||
        ((flags & CIEL_MAP_NO_ACCESS) && flags != CIEL_MAP_NO_ACCESS))
        return 0;
    bytes = ALIGN_UP(bytes, PAGE_SIZE);
    uintptr_t base = USER_MAP_BASE;
    for (uintptr_t p = base; p < USER_MAP_END; p += PAGE_SIZE) {
        uint32_t *table = private_table(space, p);
        if (table && table[(p >> 12) & 1023])
            base = p + PAGE_SIZE;
        if (p + PAGE_SIZE - base == bytes)
            break;
    }
    if (bytes > USER_MAP_END - base)
        return 0;
    for (uintptr_t p = base; p < base + bytes; p += PAGE_SIZE) {
        uint32_t *table = private_table(space, p);
        if (!table) {
            if (!user_space_has_page(space) || pmm_free_bytes() < 128 * 1024)
                goto rollback;
            table = pmm_alloc_frame();
            if (!table)
                goto rollback;
            space->fixed_pages++;
            memset(table, 0, PAGE_SIZE);
            space->directory[p >> 22] = (uintptr_t)table | PDE_USER | PDE_WRITABLE | PDE_PRESENT;
        }
        if (flags & CIEL_MAP_NO_ACCESS || (p == base && (flags & CIEL_MAP_STACK_GUARD))) {
            table[(p >> 12) & 1023] = PTE_GUARD;
            continue;
        }
        table[(p >> 12) & 1023] = PDE_USER | (flags & CIEL_MAP_PRIVATE_WRITE ? PDE_WRITABLE : 0);
#ifdef CIEL_ZRAM
        if (flags & CIEL_MAP_STACK_GUARD)
            table[(p >> 12) & 1023] |= PTE_GUARD;
#endif
        if ((flags & CIEL_MAP_POPULATE) && !user_space_touch(space, p, false))
            goto rollback;
    }
    return base;
rollback:
    user_space_release(space, base, bytes);
    return 0;
}

void user_space_activate(const user_space_t *space)
{
    __asm__ volatile("movl %0, %%cr3" : : "r"(space->directory) : "memory");
}

void user_space_kernel(void)
{
    __asm__ volatile("movl %0, %%cr3" : : "r"(page_directory) : "memory");
}

size_t user_space_pages(const user_space_t *space)
{
    size_t count = 0;
    for (uintptr_t p = USER_MAP_BASE; space->directory && p < USER_MAP_END; p += 1u << 22) {
        const uint32_t *table = private_table(space, p);
        for (unsigned i = 0; table && i < 1024; i++)
            count += !!(table[i] & PDE_PRESENT);
    }
    for (size_t i = 0; space->table && i < 1024; i++)
        if (space->table[i] & PDE_PRESENT)
            count++;
    return count;
}

size_t user_space_shared_pages(const user_space_t *space)
{
    size_t count = 0;
    for (uintptr_t p = USER_MAP_BASE; space->directory && p < USER_MAP_END; p += 1u << 22) {
        const uint32_t *table = private_table(space, p);
        for (unsigned i = 0; table && i < 1024; i++)
            count += (table[i] & (PTE_SHARED | PDE_PRESENT)) == (PTE_SHARED | PDE_PRESENT);
    }
    for (size_t i = 0; space->table && i < 1024; i++)
        if (space->table[i] & PTE_SHARED)
            count++;
    return count;
}

size_t user_space_pagetable_pages(const user_space_t *space)
{
    if (!space->directory)
        return 0;
    size_t count = 1 + (space->table != NULL);
    for (uintptr_t p = USER_MAP_BASE; p < USER_MAP_END; p += 1u << 22)
        if (private_table(space, p))
            count++;
    return count;
}

uint32_t paging_kernel_tables_kib(void)
{
    return kernel_pt_pages * (PAGE_SIZE / 1024);
}

void user_space_destroy(user_space_t *space)
{
    if (!space->directory)
        return;
    user_space_release(space, USER_MAP_BASE, USER_MAP_END - USER_MAP_BASE);
    for (size_t i = 0; i < 1024; i++)
        if ((space->table[i] & (PDE_PRESENT | PTE_SHARED)) == PDE_PRESENT)
            pmm_free_frame((void *)(uintptr_t)(space->table[i] & ~0xFFFu));
    pmm_free_frame(space->table);
    pmm_free_frame(space->directory);
    space->directory = NULL;
    space->table = NULL;
}
