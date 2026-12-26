/* Minimal 32-bit ELF loader.
 *
 * Loads PT_LOAD segments at their literal p_vaddr - correct only because
 * paging identity-maps the whole address space and every loadable image is
 * linked (non-PIE, no relocations) for a fixed address the caller reserved
 * ahead of time. There is no relocation processing here.
 */
#ifndef CIEL_ELF_H
#define CIEL_ELF_H

#include <ciel/types.h>

struct fs_node;

typedef struct {
    struct fs_node *file;
    uint32_t address, offset, filesz, memsz;
    uintptr_t pending;
} elf_backing_t;

/* The linker needs only the program headers once PT_LOAD is mapped. */
typedef struct {
    uint8_t header[52];
    uint8_t segments[16][32];
} elf_program_t;

/* Probe only the ELF header. Segment validation remains a loader operation. */
bool elf_executable(const struct fs_node *file);

/* Copies image's PT_LOAD segments into [region_base, region_base + region_size)
 * and writes the entry point to *entry_out. Every segment must fall inside
 * that region; anything else (bad magic, wrong class/machine, PIE image, a
 * segment reaching outside the region) fails the load instead of touching
 * memory outside it. */
bool elf_load(const void *image, size_t image_size, uintptr_t region_base,
              size_t region_size, void **entry_out);

/* Read the entry address of a supported ELF32 executable. */
bool elf_entry_address(const void *image, size_t image_size,
                       uintptr_t *address_out);

/* Validates an unprivileged ELF and allocates its loadable pages through map.
 * The caller activates the destination address space before the load. */
bool elf_user_load(struct fs_node *file, elf_program_t *program, elf_backing_t *backing,
                   bool (*map)(void *ctx, uintptr_t page), void *ctx,
                   void (*protect)(void *ctx, uintptr_t page),
                   void **entry_out);

#endif /* CIEL_ELF_H */
