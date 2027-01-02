#include "dynamic.h"

bool elf_write_target(const program_header_t *ph, unsigned count,
                      const user_space_t *space, uintptr_t base,
                      uintptr_t address)
{
    if (address < base)
        return false;
    uintptr_t offset = address - base;
    for (unsigned i = 0; i < count; i++)
        if (ph[i].type == ELF_LOAD && (ph[i].flags & ELF_WRITE) &&
            offset >= ph[i].vaddr &&
            ph[i].memsz >= sizeof(uint32_t) &&
            offset - ph[i].vaddr <= ph[i].memsz - sizeof(uint32_t) &&
            mapped(space, address, sizeof(uint32_t), true))
            return true;
    return false;
}

static bool resolve_tls_symbol(const symbol_t *table, uint32_t index,
                               const char *strings, uint32_t strsz,
                               const user_space_t *space,
                               const dynlink_state_t *state, unsigned local,
                               unsigned *module, uint32_t *offset,
                               const char *version, const char *filename)
{
    *module = local;
    *offset = 0;
    if (!index)
        return state->tls_size[local] != 0;
    if ((table[index].info & 15u) != STT_TLS)
        return false;
    if (table[index].section) {
        *offset = table[index].value;
        return state->tls_size[local] &&
               *offset < state->tls_size[local];
    }
    const char *name;
    if (!elf_string_at(strings, strsz, table[index].name, &name))
        return false;
    for (unsigned i = 0; i < LIB_LIMIT; i++) {
        if (!(state->mask & (1u << i)) || !state->tls_size[i])
            continue;
        uintptr_t address = 0;
        if (!elf_export_symbol(&libraries[i], space, name, &address,
                           state, i, version, filename))
            continue;
        uintptr_t block = USER_TLS_TOP - state->tls_end[i];
        if (address >= block &&
            address - block < state->tls_size[i]) {
            *module = i;
            *offset = address - block;
            return true;
        }
    }
    return false;
}

bool elf_link_relocations(const program_header_t *ph, unsigned phnum,
                          const user_space_t *space, uintptr_t base,
                          const dynamic_info_t *info,
                          const dynlink_state_t *state, unsigned slot)
{
    if (info->relsz > ELF_REL_LIMIT * sizeof(relocation_t) ||
        info->pltrelsz > ELF_REL_LIMIT * sizeof(relocation_t) ||
        info->relsz % sizeof(relocation_t) ||
        info->pltrelsz % sizeof(relocation_t) ||
        (info->relsz && (!info->rel ||
                         info->relent != sizeof(relocation_t))) ||
        (info->pltrelsz && (!info->jmprel || info->pltrel != DT_REL)))
        return false;
    if (!elf_dynamic_range(base, info->strtab, info->strsz) ||
        !elf_dynamic_range(base, info->symtab, sizeof(symbol_t)) ||
        (info->relsz && !elf_dynamic_range(base, info->rel, info->relsz)) ||
        (info->pltrelsz &&
         !elf_dynamic_range(base, info->jmprel, info->pltrelsz)) ||
        !mapped(space, base + info->strtab, info->strsz, false))
        return false;
    uint32_t symbols = 0;
    if (!elf_dynamic_symbol_count(space, base, info, &symbols) ||
        !elf_dynamic_range(base, info->symtab, symbols * sizeof(symbol_t)) ||
        !mapped(space, base + info->symtab, symbols * sizeof(symbol_t),
                false))
        return false;
    const char *strings = (const char *)(base + info->strtab);
    const symbol_t *table = (const symbol_t *)(base + info->symtab);
    version_info_t versions;
    if (!elf_read_versions(info, space, base, table, symbols, &versions))
        return false;
    const uint32_t offsets[] = { info->rel, info->jmprel };
    const uint32_t sizes[] = { info->relsz, info->pltrelsz };
    for (unsigned group = 0; group < 2; group++) {
        if (!sizes[group])
            continue;
        if (!mapped(space, base + offsets[group], sizes[group], false))
            return false;
        const relocation_t *rel = (const relocation_t *)(base + offsets[group]);
        for (unsigned n = 0; n < sizes[group] / sizeof(*rel); n++) {
            uint32_t index = rel[n].info >> 8;
            uint32_t type = rel[n].info & 255u;
            if (!elf_dynamic_range(base, rel[n].offset, sizeof(uint32_t)) ||
                !elf_write_target(ph, phnum, space, base,
                              base + rel[n].offset))
                return false;
            uint32_t *target = (uint32_t *)(base + rel[n].offset);
            const char *filename = NULL;
            const char *version = NULL;
            if (index && index < symbols && !table[index].section)
                version = elf_required_version(&versions, index, &filename);
            if (type == R_386_RELATIVE) {
                if (index || !elf_dynamic_range(base, *target, 1) ||
                    !mapped(space, base + *target, 1, false))
                    return false;
                *target += (uint32_t)base;
                continue;
            }
            if (type == R_386_TLS_TPOFF) {
                unsigned module;
                uint32_t offset;
                if (index >= symbols ||
                    !resolve_tls_symbol(table, index, strings, info->strsz,
                                        space, state, slot, &module,
                                        &offset, version, filename) ||
                    *target >= state->tls_size[module] ||
                    offset > state->tls_size[module] - 1 - *target)
                    return false;
                *target += offset - state->tls_end[module];
                continue;
            }
            if (type == R_386_TLS_DTPMOD32 ||
                type == R_386_TLS_DTPOFF32) {
                unsigned module;
                uint32_t offset;
                if (index >= symbols ||
                    !resolve_tls_symbol(table, index, strings, info->strsz,
                                        space, state, slot, &module,
                                        &offset, version, filename))
                    return false;
                if (type == R_386_TLS_DTPMOD32) {
                    if (*target)
                        return false;
                    *target = state->tls_id[module];
                } else {
                    if (*target >= state->tls_size[module] ||
                        offset > state->tls_size[module] - 1 - *target)
                        return false;
                    *target += offset;
                }
                continue;
            }
            if ((type != R_386_GLOB_DAT && type != R_386_JUMP_SLOT &&
                 type != R_386_32) || !index || index >= symbols)
                return false;
            uintptr_t symbol = 0;
            if (table[index].section) {
                if (!elf_dynamic_range(base, table[index].value, 1) ||
                    !mapped(space, base + table[index].value, 1, false))
                    return false;
                symbol = base + table[index].value;
            } else {
                const char *name;
                if (!elf_string_at(strings, info->strsz, table[index].name, &name))
                    return false;
                for (unsigned j = 0; j < LIB_LIMIT; j++)
                    if ((state->mask & (1u << j)) &&
                        elf_export_symbol(&libraries[j], space, name, &symbol,
                                      NULL, 0, version, filename))
                        break;
            }
            if (!symbol)
                return false;
            uint32_t value = (uint32_t)symbol;
            if (type == R_386_32) {
                if (value > UINT32_MAX - *target ||
                    !mapped(space, value + *target, 1, false))
                    return false;
                value += *target;
            }
            *target = value;
        }
    }
    return true;
}
