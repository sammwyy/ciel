#ifndef CIEL_ELF_DYNAMIC_H
#define CIEL_ELF_DYNAMIC_H

#include "internal.h"

/* Export tables are validated in place, never copied to the kernel stack. */
#define ELF_DYNSYM_LIMIT 1024u
#define ELF_DYNSTR_LIMIT 16384u
#define ELF_REL_LIMIT    512u

typedef struct {
    uint32_t strtab, strsz, symtab, syment, hash, gnu_hash, rel, relsz, relent, soname;
    uint32_t jmprel, pltrelsz;
    uint32_t pltrel;
    uint32_t init, init_array, init_array_size;
    uint32_t fini, fini_array, fini_array_size;
    uint32_t versym, verdef, verdefnum, verneed, verneednum;
    uint32_t needed[LIB_LIMIT];
    unsigned needed_count;
} dynamic_info_t;

typedef struct {
    const uint16_t *symbols;
    struct {
        uint16_t index;
        const char *name;
    } definitions[16];
    struct {
        uint16_t index;
        const char *name;
        const char *file;
    } requirements[16];
    unsigned definition_count, requirement_count;
} version_info_t;

typedef struct {
    const shared_library_t *library;
    const char *strings;
    const symbol_t *table;
    uint32_t strsz, count;
    version_info_t versions;
} export_view_t;

bool elf_import(export_view_t *view, const shared_library_t *library,
                const user_space_t *space, const char *name, uintptr_t *address,
                const char *version, const char *filename);

int elf_handle_index(const dynlink_state_t *state, int handle);
bool elf_read_dynamic(uintptr_t address, size_t bytes, dynamic_info_t *info);
bool elf_string_at(const char *strings, uint32_t size, uint32_t offset,
                   const char **value);
bool elf_dynamic_range(uintptr_t base, uint32_t offset, size_t length);
bool elf_read_versions(const dynamic_info_t *info,
                       const user_space_t *space, uintptr_t base,
                       const symbol_t *symbols, uint32_t count,
                       version_info_t *versions);
const char *elf_required_version(const version_info_t *versions,
                                 uint32_t index, const char **file);
bool elf_version_matches(const version_info_t *versions, uint32_t index,
                         const char *requested);
bool elf_dynamic_symbol_count(const user_space_t *space, uintptr_t base,
                              const dynamic_info_t *info, uint32_t *count);
bool elf_export_symbol(const shared_library_t *library,
                       const user_space_t *space, const char *name,
                       uintptr_t *address,
                       const dynlink_state_t *state, unsigned slot,
                       const char *requested, const char *filename);
bool elf_write_target(const program_header_t *ph, unsigned count,
                      const user_space_t *space, uintptr_t base,
                      uintptr_t address);
bool elf_link_relocations(const program_header_t *ph, unsigned phnum,
                          const user_space_t *space, uintptr_t base,
                          const dynamic_info_t *info,
                          const dynlink_state_t *state, unsigned slot);
bool elf_append_initializers(const program_header_t *ph, unsigned count,
                             const user_space_t *space, uintptr_t base,
                             const dynamic_info_t *info,
                             dynlink_state_t *state);
bool elf_append_finalizers(const program_header_t *ph, unsigned count,
                           const user_space_t *space, uintptr_t base,
                           const dynamic_info_t *info, unsigned slot,
                           dynlink_state_t *state);

#endif
