#include "dynamic.h"

bool elf_dynamic_symbol_count(const user_space_t *space, uintptr_t base,
                              const dynamic_info_t *info, uint32_t *count)
{
    if (info->hash) {
        if (!elf_dynamic_range(base, info->hash, 8) ||
            !mapped(space, base + info->hash, 8, false))
            return false;
        *count = ((const uint32_t *)(base + info->hash))[1];
        return *count > 0 && *count <= ELF_DYNSYM_LIMIT;
    }
    if (!info->gnu_hash ||
        !elf_dynamic_range(base, info->gnu_hash, 16) ||
        !mapped(space, base + info->gnu_hash, 16, false))
        return false;
    const uint32_t *header = (const uint32_t *)(base + info->gnu_hash);
    uint32_t buckets = header[0], first = header[1], bloom = header[2];
    if (!buckets || buckets > ELF_DYNSYM_LIMIT || !bloom || bloom > ELF_DYNSYM_LIMIT / 4 ||
        !first || first > ELF_DYNSYM_LIMIT)
        return false;
    size_t table_size = 16 + (size_t)(bloom + buckets) * sizeof(uint32_t);
    if (!elf_dynamic_range(base, info->gnu_hash, table_size) ||
        !mapped(space, base + info->gnu_hash, table_size, false))
        return false;
    const uint32_t *bucket = (const uint32_t *)(base + info->gnu_hash +
                                                16 + bloom * 4u);
    uint32_t maximum = first;
    for (uint32_t i = 0; i < buckets; i++) {
        if (!bucket[i])
            continue;
        if (bucket[i] < first || bucket[i] >= ELF_DYNSYM_LIMIT)
            return false;
        bool terminated = false;
        for (uint32_t n = bucket[i]; n < ELF_DYNSYM_LIMIT; n++) {
            size_t end = table_size + ((size_t)n - first + 1) * 4u;
            if (!elf_dynamic_range(base, info->gnu_hash, end) ||
                !mapped(space, base + info->gnu_hash + end - 4, 4, false))
                return false;
            uint32_t chain = *(const uint32_t *)(base + info->gnu_hash +
                                                 end - 4);
            if (n + 1 > maximum)
                maximum = n + 1;
            if (chain & 1u) {
                terminated = true;
                break;
            }
        }
        if (!terminated)
            return false;
    }
    /* Undefined symbols are not in GNU hash buckets; a contiguous dynsym
     * followed by dynstr also bounds the executable's import table. */
    if (info->strtab > info->symtab &&
        !(info->gnu_hash > info->symtab &&
          info->gnu_hash < info->strtab)) {
        uint32_t bytes = info->strtab - info->symtab;
        if (bytes % sizeof(symbol_t) == 0 &&
            bytes / sizeof(symbol_t) >= maximum &&
            bytes / sizeof(symbol_t) <= ELF_DYNSYM_LIMIT)
            maximum = bytes / sizeof(symbol_t);
    }
    *count = maximum;
    return true;
}

static bool prepare_exports(export_view_t *view, const shared_library_t *library,
                            const user_space_t *space)
{
    view->library = NULL;
    const elf_header_t *header = library->header;
    const program_header_t *ph = programs(header, header);
    for (unsigned i = 0; i < header->phnum; i++) {
        if (ph[i].type != ELF_DYNAMIC || ph[i].filesz > ph[i].memsz ||
            ph[i].vaddr >= library->span ||
            ph[i].filesz > library->span - ph[i].vaddr)
            continue;
        uintptr_t dyn = library->base + ph[i].vaddr;
        if (!mapped(space, dyn, ph[i].filesz, false))
            return false;
        dynamic_info_t info;
        if (!elf_read_dynamic(dyn, ph[i].filesz, &info) ||
            (!info.hash && !info.gnu_hash) || !info.strtab || !info.symtab ||
            !info.strsz || info.strsz > ELF_DYNSTR_LIMIT ||
            info.syment != sizeof(symbol_t) ||
            !elf_dynamic_range(library->base, info.strtab, info.strsz) ||
            !elf_dynamic_range(library->base, info.symtab, sizeof(symbol_t)))
            return false;
        uint32_t symbols = 0;
        if (!elf_dynamic_symbol_count(space, library->base, &info, &symbols) ||
            !mapped(space, library->base + info.strtab, info.strsz, false) ||
            !mapped(space, library->base + info.symtab,
                    symbols * sizeof(symbol_t), false))
            return false;
        const char *strings = (const char *)(library->base + info.strtab);
        const symbol_t *table = (const symbol_t *)(library->base + info.symtab);
        if (!elf_read_versions(&info, space, library->base, table,
                               symbols, &view->versions))
            return false;
        view->library = library;
        view->strings = strings;
        view->table = table;
        view->count = symbols;
        view->strsz = info.strsz;
        return true;
    }
    return false;
}

static bool lookup(export_view_t *view, const shared_library_t *library,
                   const user_space_t *space, const char *name, uintptr_t *address,
                   const dynlink_state_t *state, unsigned slot,
                   const char *requested, const char *filename)
{
    if ((filename && strcmp(filename, library->file->name)) ||
        (view->library != library && !prepare_exports(view, library, space)))
        return false;
    const symbol_t *table = view->table;
    for (uint32_t n = 1; n < view->count; n++) {
        const char *candidate;
        if (!table[n].section || (table[n].info >> 4) != 1 ||
            !elf_string_at(view->strings, view->strsz, table[n].name, &candidate) ||
            strcmp(candidate, name) || !elf_version_matches(&view->versions, n, requested))
            continue;
        if ((table[n].info & 15) == STT_TLS) {
            if (!state || !state->tls_size[slot] || table[n].value >= state->tls_size[slot] ||
                table[n].size > state->tls_size[slot] - table[n].value)
                return false;
            *address = USER_TLS_TOP - state->tls_end[slot] + table[n].value;
            return mapped(space, *address, table[n].size ? table[n].size : 1, true);
        }
        if (((table[n].info & 15) == 2 || (table[n].info & 15) == 1) &&
            table[n].value < library->span &&
            mapped(space, library->base + table[n].value, 1, false) &&
            ((table[n].info & 15) != 2 ||
             !((space->table[(library->base + table[n].value - USER_BASE) / PAGE_SIZE]) &
               2u))) {
            *address = library->base + table[n].value;
            return true;
        }
    }
    return false;
}

bool elf_import(export_view_t *view, const shared_library_t *library,
                const user_space_t *space, const char *name, uintptr_t *address,
                const char *version, const char *filename)
{
    return lookup(view, library, space, name, address, NULL, 0, version, filename);
}

bool elf_export_symbol(const shared_library_t *library, const user_space_t *space,
                       const char *name, uintptr_t *address, const dynlink_state_t *state,
                       unsigned slot, const char *version, const char *filename)
{
    export_view_t view = {.library = NULL};
    return lookup(&view, library, space, name, address, state, slot, version, filename);
}

uintptr_t dynlink_symbol(int handle, const char *name,
                         const user_space_t *space,
                         const dynlink_state_t *state,
                         const char *version)
{
    if (!name || !space || !state ||
        (handle = elf_handle_index(state, handle)) < 1 ||
        !(state->mask & (1u << (handle - 1))) ||
        !state->opens[handle - 1])
        return 0;
    uintptr_t address = 0;
    if (!elf_export_symbol(&libraries[handle - 1], space, name, &address,
                       state, (unsigned)(handle - 1), version, NULL))
        return 0;
    return address;
}
