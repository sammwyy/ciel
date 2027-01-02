#include "dynamic.h"

static void clear_tls(dynlink_state_t *state, unsigned slot)
{
    if (state->tls_id[slot]) {
        unsigned id = state->tls_id[slot] - 1;
        ((uint32_t *)USER_TLS_TOP)[CIEL_TLS_BASE_WORD(id)] = 0;
        ((uint32_t *)USER_TLS_TOP)[CIEL_TLS_SIZE_WORD(id)] = 0;
        state->tls_id[slot] = 0;
        state->tls_size[slot] = state->tls_end[slot] = 0;
    }
}

static bool link_library(unsigned slot, user_space_t *space,
                         dynlink_state_t *state, uint32_t visiting);

static bool open_recursive(const char *name, user_space_t *space,
                           dynlink_state_t *state, uint32_t visiting,
                           int *slot_out)
{
    int slot = library_slot(name, state);
    state->required_origin = 0; /* transitive dependencies use normal policy */
    if (slot < 0)
        return false;
    uint32_t bit = 1u << slot;
    if ((visiting & bit) || __builtin_popcount(visiting) >= 12)
        return false;
    if (!(state->mask & bit)) {
        state->mask |= bit;
        libraries[slot].users++;
        if (!load_library(&libraries[slot], space))
            return false;
        if (!link_library((unsigned)slot, space, state, visiting | bit)) {
            klog("[ld  ] incompatible %s\n", name);
            return false;
        }
    }
    *slot_out = slot;
    return true;
}

int dynlink_open(const char *name, user_space_t *space, dynlink_state_t *state)
{
    if (!name || !space || !state || state->close_mask)
        return -1;
    dynlink_state_t transaction = *state;
    if (transaction.next_initializer == transaction.initializer_count)
        transaction.next_initializer = transaction.initializer_count = 0;
    uint32_t original = state->mask;
    int slot = -1;
    bool ok = open_recursive(name, space, &transaction, 0, &slot);
    if (!ok || transaction.opens[slot] == 255u ||
        transaction.generation[slot] >= (INT32_MAX / LIB_LIMIT) - 1) {
        klog("[ld  ] rejected %s\n", name);
        for (unsigned i = 0; i < LIB_LIMIT; i++) {
            if (!(transaction.mask & (1u << i)) || (original & (1u << i)))
                continue;
            clear_tls(&transaction, i);
            for (unsigned p = 0; p < libraries[i].span / PAGE_SIZE; p++)
                user_space_unmap(space, libraries[i].base + p * PAGE_SIZE);
        }
        release_mask(transaction.mask & ~original);
        dynlink_reclaim();
        return -1;
    }
    transaction.opens[slot]++;
    *state = transaction;
    return state->generation[slot] * LIB_LIMIT + slot + 1;
}

int elf_handle_index(const dynlink_state_t *state, int handle)
{
    if (!state || handle < 1)
        return -1;
    unsigned index = (handle - 1) % LIB_LIMIT;
    return state->generation[index] == (handle - 1) / LIB_LIMIT ? (int)index + 1 : -1;
}

static uint32_t reachable_after_close(const dynlink_state_t *state, int handle)
{
    uint32_t reachable = state->needed_roots;
    for (unsigned i = 0; i < LIB_LIMIT; i++)
        if (state->opens[i] > (handle == (int)i + 1 ? 1u : 0u))
            reachable |= 1u << i;
    for (;;) {
        uint32_t previous = reachable;
        for (unsigned i = 0; i < LIB_LIMIT; i++)
            if (reachable & (1u << i))
                reachable |= state->dependencies[i];
        if (previous == reachable)
            return reachable;
    }
}

int dynlink_prepare_close(int handle, dynlink_state_t *state)
{
    handle = elf_handle_index(state, handle);
    if (!state || state->close_mask || handle < 1 ||
        handle > (int)LIB_LIMIT || !state->opens[handle - 1])
        return -1;
    uint32_t removed = state->mask & ~reachable_after_close(state, handle);
    for (unsigned i = 0; i < state->finalizer_count; i++)
        if ((removed & (1u << state->finalizers[i].slot)) &&
            state->finalizers[i].address) {
            state->close_mask = removed;
            state->close_cursor = state->finalizer_count;
            state->close_handle = handle;
            return 1;
        }
    return 0;
}

uintptr_t dynlink_close_next_finalizer(dynlink_state_t *state)
{
    if (!state || !state->close_mask)
        return 0;
    while (state->close_cursor) {
        dynlink_finalizer_t *entry =
            &state->finalizers[--state->close_cursor];
        if (!(state->close_mask & (1u << entry->slot)) || !entry->address)
            continue;
        uintptr_t callback = entry->address;
        entry->address = 0;
        return callback;
    }
    return 0;
}

int dynlink_close(int handle, user_space_t *space, dynlink_state_t *state)
{
    handle = elf_handle_index(state, handle);
    if (!space || !state || handle < 1 || handle > (int)LIB_LIMIT ||
        !state->opens[handle - 1] ||
        (state->close_mask &&
         (state->close_handle != handle || state->close_cursor)))
        return -1;
    if (!state->close_mask) {
        uint32_t removed =
            state->mask & ~reachable_after_close(state, handle);
        for (unsigned i = 0; i < state->finalizer_count; i++)
            if ((removed & (1u << state->finalizers[i].slot)) &&
                state->finalizers[i].address)
                return -1;
    }
    state->close_mask = 0;
    state->close_handle = 0;
    if (!--state->opens[handle - 1])
        state->generation[handle - 1]++;
    uint32_t reachable = reachable_after_close(state, 0);
    uint32_t removed = state->mask & ~reachable;
    for (unsigned i = 0; i < LIB_LIMIT; i++) {
        if (!(removed & (1u << i)))
            continue;
        for (unsigned p = 0; p < libraries[i].span / PAGE_SIZE; p++)
            user_space_unmap(space, libraries[i].base + p * PAGE_SIZE);
        state->dependencies[i] = 0;
        clear_tls(state, i);
    }
    state->mask &= reachable;
    unsigned remaining = state->next_initializer;
    for (unsigned i = remaining; i < state->initializer_count; i++) {
        uintptr_t callback = state->initializers[i];
        bool unloaded = false;
        for (unsigned j = 0; j < LIB_LIMIT; j++)
            if ((removed & (1u << j)) &&
                callback >= libraries[j].base &&
                callback - libraries[j].base < libraries[j].span)
                unloaded = true;
        if (!unloaded)
            state->initializers[remaining++] = callback;
    }
    state->initializer_count = remaining;
    remaining = 0;
    for (unsigned i = 0; i < state->finalizer_count; i++)
        if (!(removed & (1u << state->finalizers[i].slot)) &&
            state->finalizers[i].address)
            state->finalizers[remaining++] = state->finalizers[i];
    state->finalizer_count = remaining;
    release_mask(removed);
    return 0;
}

static bool link_library(unsigned slot, user_space_t *space,
                         dynlink_state_t *state, uint32_t visiting)
{
    shared_library_t *library = &libraries[slot];
    const fs_node_t *file = library->file;
    const elf_header_t *header = library->header;
    const program_header_t *ph = programs(header, header);
    if (!load_tls(header, header, space, slot, state))
        return false;
    const program_header_t *dynamic = NULL;
    for (unsigned i = 0; i < header->phnum; i++)
        if (ph[i].type == ELF_DYNAMIC) {
            if (dynamic)
                return false;
            dynamic = &ph[i];
        }
    if (!dynamic || dynamic->filesz > dynamic->memsz ||
        !elf_dynamic_range(library->base, dynamic->vaddr,
                                   dynamic->filesz) ||
        !mapped(space, library->base + dynamic->vaddr,
                dynamic->filesz, false))
        return false;
    dynamic_info_t info;
    if (!elf_read_dynamic(library->base + dynamic->vaddr,
                      dynamic->filesz, &info) ||
        (!info.hash && !info.gnu_hash) || !info.strtab || !info.symtab ||
        !info.strsz || info.strsz > ELF_DYNSTR_LIMIT ||
        info.syment != sizeof(symbol_t) ||
        !elf_dynamic_range(library->base, info.strtab, info.strsz) ||
        !mapped(space, library->base + info.strtab, info.strsz, false))
        return false;
    const char *strings = (const char *)(library->base + info.strtab);
    const char *soname;
    if (!info.soname || !elf_string_at(strings, info.strsz, info.soname, &soname) ||
        strcmp(soname, file->name))
        return false;
    uint32_t dependencies = 0;
    for (unsigned i = 0; i < info.needed_count; i++) {
        const char *name;
        int dependency;
        if (!elf_string_at(strings, info.strsz, info.needed[i], &name) ||
            !open_recursive(name, space, state, visiting, &dependency))
            return false;
        dependencies |= 1u << dependency;
    }
    if (!elf_link_relocations(ph, header->phnum, space, library->base,
                          &info, state, slot) ||
        !elf_append_initializers(ph, header->phnum, space, library->base,
                             &info, state) ||
        !elf_append_finalizers(ph, header->phnum, space, library->base,
                           &info, slot, state))
        return false;
    state->dependencies[slot] = dependencies;
    return true;
}

bool dynlink_load(const void *image, size_t size, user_space_t *space,
                  dynlink_state_t *state)
{
    const elf_header_t *header;
    if (!valid_image(image, size, ELF_EXEC, &header))
        return false;
    const program_header_t *ph = programs(image, header);
    const program_header_t *dynamic = NULL;
    for (unsigned i = 0; i < header->phnum; i++)
        if (ph[i].type == ELF_INTERP || ph[i].type == ELF_TLS)
            return false;
    for (unsigned i = 0; i < header->phnum; i++)
        if (ph[i].type == ELF_DYNAMIC && ph[i].filesz) {
            if (dynamic)
                return false;
            dynamic = &ph[i];
        }
    if (!dynamic)
        return true;
    if (dynamic->filesz > dynamic->memsz ||
        !mapped(space, dynamic->vaddr, dynamic->filesz, false))
        return false;
    dynamic_info_t info;
    if (!elf_read_dynamic(dynamic->vaddr, dynamic->filesz, &info) ||
        !info.needed_count || info.strsz > ELF_DYNSTR_LIMIT || !info.strsz ||
        !info.strtab || !info.symtab || (!info.hash && !info.gnu_hash) ||
        info.syment != sizeof(symbol_t) ||
        !mapped(space, info.strtab, info.strsz, false) ||
        !elf_dynamic_range(0, info.symtab, sizeof(symbol_t)))
        return false;
    uint32_t symbol_count = 0;
    if (!elf_dynamic_symbol_count(space, 0, &info, &symbol_count) ||
        !mapped(space, info.symtab, symbol_count * sizeof(symbol_t), false))
        return false;
    const char *strings = (const char *)(uintptr_t)info.strtab;
    const symbol_t *symbols = (const symbol_t *)(uintptr_t)info.symtab;
    version_info_t versions;
    if (!elf_read_versions(&info, space, 0, symbols, symbol_count, &versions))
        return false;
    uint32_t loaded = 0;
    for (unsigned i = 0; i < info.needed_count; i++) {
        const char *name;
        if (!elf_string_at(strings, info.strsz, info.needed[i], &name))
            return false;
        int handle = elf_handle_index(state, dynlink_open(name, space, state));
        if (handle < 1 || (loaded & (1u << (handle - 1))))
            return false;
        state->needed_roots |= 1u << (handle - 1);
        state->opens[handle - 1]--;
        loaded |= 1u << (handle - 1);
    }
    if (info.init || info.init_array || info.init_array_size ||
        info.fini || info.fini_array || info.fini_array_size ||
        info.rel || info.relsz ||
        (info.pltrelsz && (info.pltrel != DT_REL || !info.jmprel)) ||
        info.pltrelsz > ELF_REL_LIMIT * sizeof(relocation_t) ||
        info.pltrelsz % sizeof(relocation_t) ||
        (info.pltrelsz &&
         !mapped(space, info.jmprel, info.pltrelsz, false)))
        return false;
    const relocation_t *relocations = (const relocation_t *)(uintptr_t)info.jmprel;
    /* Reuse a validated view only while patching this executable's PLT.
     * No library writes, address-space switch or user execution in this loop. */
    export_view_t exports = {.library = NULL};
    for (unsigned i = 0; i < info.pltrelsz / sizeof(*relocations); i++) {
        uint32_t index = relocations[i].info >> 8;
        uint32_t type = relocations[i].info & 255u;
        const char *name;
        if ((type != R_386_JUMP_SLOT && type != R_386_GLOB_DAT) ||
            !index || index >= symbol_count ||
            !elf_string_at(strings, info.strsz, symbols[index].name, &name) ||
            !elf_write_target(ph, header->phnum, space, 0,
                          relocations[i].offset))
            return false;
        uintptr_t target = 0;
        const char *filename = NULL;
        const char *version = elf_required_version(&versions, index, &filename);
        for (unsigned j = 0; j < LIB_LIMIT; j++)
            if ((loaded & (1u << j)) &&
                elf_import(&exports, &libraries[j], space, name, &target, version, filename))
                break;
        if (!target)
            return false;
        *(uint32_t *)(uintptr_t)relocations[i].offset = (uint32_t)target;
    }
    return true;
}
