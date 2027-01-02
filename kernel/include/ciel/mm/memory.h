/* Physical memory manager. */
#ifndef CIEL_MM_H
#define CIEL_MM_H

#include <ciel/boot_info.h>
#include <ciel/types.h>

#define PAGE_SIZE 4096u

void  pmm_init(const boot_info_t *info);
void *pmm_alloc_frame(void);
void *pmm_alloc_contig(size_t frames);
/* Below 16 MiB and wholly within one 64 KiB DMA window. */
void *pmm_alloc_isa(size_t frames);
/* Grow an owned run only if all adjacent frames are free. */
bool  pmm_extend_contig(void *base, size_t current, size_t additional);
void  pmm_free_frame(void *frame);
void  pmm_free_contig(void *base, size_t frames);
void  pmm_reserve_range(uintptr_t base, size_t length);
/* True only when the complete range is reported as usable RAM. */
bool  pmm_range_is_ram(uintptr_t base, size_t length);

uint64_t pmm_total_bytes(void);
uint64_t pmm_managed_bytes(void);
uint64_t pmm_free_bytes(void);
uint64_t pmm_used_bytes(void);
uint32_t pmm_peak_kib(void);
uint32_t pmm_kernel_kib(void);
uint32_t pmm_reserved_kib(void);
size_t   pmm_region_count(void);

/* Kernel heap bootstrap (implemented in mm/heap.c). */
void heap_init(void);

/* Identity-mapped paging (implemented in mm/paging.c). Physical and virtual
 * addresses stay equal, so nothing else needs to change: it exists so an
 * SMP application processor can be handed a valid CR3 during its own
 * bring-up, and so the kernel is no longer permanently committed to the
 * "no paging" design. */
void paging_init(void);
bool paging_framebuffer_wc(const boot_framebuffer_t *mode);
bool paging_module_permissions(uintptr_t page, bool writable);
uint32_t paging_kernel_tables_kib(void);
void paging_activate(void); /* per-CPU: load CR3/CR4/CR0 for an SMP AP core */

#endif /* CIEL_MM_H */
