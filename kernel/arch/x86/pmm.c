/* Physical page frame allocator.
 *
 * Identity-mapped paging keeps physical and virtual addresses equal.
 * All frames start reserved; boot-reported usable regions are released,
 * then low memory and the kernel image are reserved again.
 */

#include <ciel/kernel.h>
#include <ciel/mm/memory.h>
#include <ciel/mm/user_vm.h>
#include <ciel/sched/spinlock.h>
#include <ciel/lib/string.h>

#define MAX_FRAMES          (1u << 20) /* 4 GiB / 4 KiB */
#define SMALL_BITMAP_WORDS  256u       /* 1 KiB inline bitmap covers up to 32 MiB */
#define SMALL_BITMAP_FRAMES (SMALL_BITMAP_WORDS * 32u)

extern uint8_t __kernel_start[];
extern uint8_t __kernel_end[];

static uint32_t  small_bitmap[SMALL_BITMAP_WORDS];
static uint32_t *bitmap = small_bitmap;
static size_t    bitmap_frames = SMALL_BITMAP_FRAMES;
static uint64_t  total_bytes;
static uint64_t  used_frames;
static uint32_t  peak_frames;
static uint32_t  kernel_image_frames;
static uint32_t  boot_reserved_frames;
static uint64_t  managed_frames;
static size_t    regions;
static size_t    search_hint;
static spinlock_t pmm_lock = SPINLOCK_INIT;
static const boot_info_t *memory_map;

bool pmm_range_is_ram(uintptr_t base, size_t length)
{
    if (!memory_map || !length || (uint64_t)base + length > 0x100000000ULL)
        return false;

    for (size_t i = 0; i < memory_map->memory_count; i++) {
        const boot_memory_entry_t *e = &memory_map->memory[i];
        if (e->type == BOOT_MEMORY_USABLE && (uint64_t)base >= e->base &&
            (uint64_t)base + length - e->base <= e->length)
            return true;
    }
    return false;
}

static inline bool frame_used(size_t idx)
{
    return (bitmap[idx / 32] & (1u << (idx % 32))) != 0;
}

static inline void frame_mark_used(size_t idx)
{
    if (!frame_used(idx)) {
        bitmap[idx / 32] |= (1u << (idx % 32));
        used_frames++;
        if (used_frames > peak_frames)
            peak_frames = used_frames;
    }
}

static inline void frame_mark_free(size_t idx)
{
    if (frame_used(idx)) {
        bitmap[idx / 32] &= ~(1u << (idx % 32));
        used_frames--;
    }
}

static void reserve_range_locked(uintptr_t base, size_t length)
{
    if (length == 0)
        return;
    size_t first = base / PAGE_SIZE;
    size_t last  = (base + length - 1) / PAGE_SIZE;
    for (size_t i = first; i <= last && i < bitmap_frames; i++)
        frame_mark_used(i);
}

void pmm_reserve_range(uintptr_t base, size_t length)
{
    bool saved = spin_lock_irqsave(&pmm_lock);
    reserve_range_locked(base, length);
    spin_unlock_irqrestore(&pmm_lock, saved);
}

static void release_range(uint64_t base, uint64_t length)
{
    uint64_t start = ALIGN_UP(base, PAGE_SIZE);
    uint64_t end   = ALIGN_DOWN(base + length, PAGE_SIZE);

    if (end <= start)
        return;
    uint64_t limit = (uint64_t)bitmap_frames * PAGE_SIZE;
    if (start >= limit)
        return;
    if (end > limit)
        end = limit;

    for (uint64_t addr = start; addr < end; addr += PAGE_SIZE) {
        size_t idx = (size_t)(addr / PAGE_SIZE);
        if (frame_used(idx))
            managed_frames++;
        frame_mark_free(idx);
    }
}

static bool range_overlaps(uint64_t a0, uint64_t a1, uint64_t b0, uint64_t b1)
{
    return a0 < b1 && b0 < a1;
}

static uintptr_t place_bitmap(const boot_info_t *info, size_t bytes)
{
    uint64_t kstart = ALIGN_DOWN((uintptr_t)__kernel_start, PAGE_SIZE);
    uint64_t kend   = ALIGN_UP((uintptr_t)__kernel_end, PAGE_SIZE);
    uint64_t istart = ALIGN_DOWN((uintptr_t)info, PAGE_SIZE);
    uint64_t iend   = ALIGN_UP((uintptr_t)info + sizeof(*info), PAGE_SIZE);
    uint64_t limit  = (uint64_t)MAX_FRAMES * PAGE_SIZE;

    for (size_t i = 0; i < info->memory_count; i++) {
        const boot_memory_entry_t *e = &info->memory[i];
        if (e->type != BOOT_MEMORY_USABLE)
            continue;
        uint64_t start = ALIGN_UP(e->base, PAGE_SIZE);
        uint64_t end   = ALIGN_DOWN(e->base + e->length, PAGE_SIZE);
        if (start < 0x100000u)
            start = 0x100000u;
        if (end > limit)
            end = limit;
        while (start + bytes <= end) {
            uint64_t cand_end = start + bytes;
            if (range_overlaps(start, cand_end, kstart, kend)) {
                start = kend;
                continue;
            }
            if (range_overlaps(start, cand_end, istart, iend)) {
                start = iend;
                continue;
            }
            if (range_overlaps(start, cand_end, USER_BASE, USER_MAP_END)) {
                start = USER_MAP_END;
                continue;
            }
            return (uintptr_t)start;
        }
    }
    return 0;
}

void pmm_init(const boot_info_t *info)
{
    if (!info || !info->memory_count ||
        info->memory_count > BOOT_MEMORY_ENTRIES)
        panic("boot: invalid memory map");

    uint64_t max_end = 0;
    uint64_t limit = (uint64_t)MAX_FRAMES * PAGE_SIZE;
    for (size_t i = 0; i < info->memory_count; i++) {
        const boot_memory_entry_t *e = &info->memory[i];
        if (e->type != BOOT_MEMORY_USABLE)
            continue;
        uint64_t end = ALIGN_DOWN(e->base + e->length, PAGE_SIZE);
        if (end > limit)
            end = limit;
        if (end > max_end)
            max_end = end;
    }

    size_t frames = (size_t)ALIGN_UP(max_end / PAGE_SIZE, 32u);
    if (frames < 32u)
        frames = 32u;
    if (frames > MAX_FRAMES)
        frames = MAX_FRAMES;

    uintptr_t dyn_base = 0;
    size_t dyn_bytes = 0;
    if (frames <= SMALL_BITMAP_FRAMES) {
        bitmap = small_bitmap;
        bitmap_frames = frames;
    } else {
        size_t need = ALIGN_UP((frames / 32u) * sizeof(uint32_t), PAGE_SIZE);
        dyn_base = place_bitmap(info, need);
        if (dyn_base) {
            bitmap = (uint32_t *)dyn_base;
            bitmap_frames = frames;
            dyn_bytes = need;
        } else {
            bitmap = small_bitmap;
            bitmap_frames = SMALL_BITMAP_FRAMES;
        }
    }

    memset(bitmap, 0xFF, (bitmap_frames / 32u) * sizeof(uint32_t)); /* everything reserved */
    used_frames    = bitmap_frames;
    managed_frames = 0;
    total_bytes    = 0;
    regions        = 0;

    memory_map = info;
    for (size_t i = 0; i < info->memory_count; i++) {
        const boot_memory_entry_t *e = &info->memory[i];
        if (e->type != BOOT_MEMORY_USABLE)
            continue;
        regions++;
        total_bytes += e->length;
        release_range(e->base, e->length);
    }

    /* The boot information resides below the first megabyte. */
    uint64_t before_low = pmm_used_bytes() / PAGE_SIZE;
    pmm_reserve_range(0, 0x100000);
    /* Identity mappings in this range are replaced on user CR3 switches. */
    pmm_reserve_range(USER_BASE, USER_MAP_END - USER_BASE);
    uint64_t after_low = pmm_used_bytes() / PAGE_SIZE;
    pmm_reserve_range((uintptr_t)__kernel_start,
                      (size_t)(__kernel_end - __kernel_start));
    if (dyn_bytes)
        pmm_reserve_range(dyn_base, dyn_bytes);
    uint64_t after_kernel = pmm_used_bytes() / PAGE_SIZE;
    boot_reserved_frames = (uint32_t)(after_low - before_low);
    kernel_image_frames  = (uint32_t)(after_kernel - after_low);

    search_hint = 0x100000 / PAGE_SIZE;
    peak_frames = used_frames;
}

void *pmm_alloc_frame(void)
{
    return pmm_alloc_contig(1);
}

static void *allocate(size_t frames, size_t limit, size_t boundary)
{
    if (frames == 0)
        return NULL;
    if (limit > bitmap_frames)
        limit = bitmap_frames;

    bool saved = spin_lock_irqsave(&pmm_lock);

    size_t run   = 0;
    size_t start = 0;
    void  *result = NULL;

    for (size_t pass = 0; pass < 2 && !result; pass++) {
        size_t begin = pass == 0 ? MIN(search_hint, limit) : 0;
        size_t end   = pass == 0 ? limit : MIN(search_hint, limit);
        run          = 0;
        for (size_t i = begin; i < end; i++) {
            /* Skip fully used words quickly. */
            if ((i % 32) == 0 && bitmap[i / 32] == 0xFFFFFFFFu) {
                run = 0;
                i += 31;
                continue;
            }
            if (frame_used(i)) {
                run = 0;
                continue;
            }
            if (boundary && !(i & (boundary - 1)))
                run = 0;
            if (run == 0)
                start = i;
            if (++run == frames) {
                for (size_t j = start; j < start + frames; j++)
                    frame_mark_used(j);
                search_hint = start + frames;
                result = (void *)(uintptr_t)(start * PAGE_SIZE);
                break;
            }
        }
    }

    spin_unlock_irqrestore(&pmm_lock, saved);
    return result; /* NULL: out of physical memory */
}

void *pmm_alloc_contig(size_t frames)
{
    return allocate(frames, bitmap_frames, 0);
}

void *pmm_alloc_isa(size_t frames)
{
    return allocate(frames, 0x1000000 / PAGE_SIZE, 0x10000 / PAGE_SIZE);
}

bool pmm_extend_contig(void *base, size_t current, size_t additional)
{
    uintptr_t addr = (uintptr_t)base;
    size_t first = addr / PAGE_SIZE;
    if (!addr || addr % PAGE_SIZE || !current || first > bitmap_frames ||
        current > bitmap_frames - first || additional > bitmap_frames - first - current)
        return false;
    size_t start = first + current;
    bool saved = spin_lock_irqsave(&pmm_lock);
    for (size_t i = start; i < start + additional; i++)
        if (frame_used(i)) {
            spin_unlock_irqrestore(&pmm_lock, saved);
            return false;
        }
    for (size_t i = start; i < start + additional; i++)
        frame_mark_used(i);
    spin_unlock_irqrestore(&pmm_lock, saved);
    return true;
}

void pmm_free_frame(void *frame)
{
    pmm_free_contig(frame, 1);
}

void pmm_free_contig(void *base, size_t frames)
{
    uintptr_t addr = (uintptr_t)base;
    if (addr == 0 || (addr % PAGE_SIZE) != 0)
        return;

    bool saved = spin_lock_irqsave(&pmm_lock);
    size_t first = addr / PAGE_SIZE;
    for (size_t i = 0; i < frames && first + i < bitmap_frames; i++)
        frame_mark_free(first + i);
    if (first < search_hint)
        search_hint = first;
    spin_unlock_irqrestore(&pmm_lock, saved);
}

uint64_t pmm_total_bytes(void)
{
    return total_bytes;
}

uint64_t pmm_managed_bytes(void)
{
    return managed_frames * (uint64_t)PAGE_SIZE;
}

uint32_t pmm_peak_kib(void)
{
    return (peak_frames - (bitmap_frames - managed_frames)) * (PAGE_SIZE / 1024);
}

uint32_t pmm_kernel_kib(void)
{
    return kernel_image_frames * (PAGE_SIZE / 1024);
}

uint32_t pmm_reserved_kib(void)
{
    return boot_reserved_frames * (PAGE_SIZE / 1024);
}

uint64_t pmm_used_bytes(void)
{
    uint64_t unmanaged = bitmap_frames - managed_frames;
    uint64_t used      = used_frames > unmanaged ? used_frames - unmanaged : 0;
    return used * PAGE_SIZE;
}

uint64_t pmm_free_bytes(void)
{
    uint64_t managed = managed_frames * (uint64_t)PAGE_SIZE;
    uint64_t used    = pmm_used_bytes();
    return managed > used ? managed - used : 0;
}

size_t pmm_region_count(void)
{
    return regions;
}
