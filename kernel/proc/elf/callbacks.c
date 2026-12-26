#include "dynamic.h"

static bool executable_library_address(const program_header_t *ph,
                                       unsigned count,
                                       const user_space_t *space,
                                       uintptr_t base, uintptr_t address)
{
    if (address < base || !elf_dynamic_range(base, address - base, 1) ||
        !mapped(space, address, 1, false) ||
        (space->table[(address - USER_BASE) / PAGE_SIZE] & 2u))
        return false;
    for (unsigned i = 0; i < count; i++)
        if (ph[i].type == ELF_LOAD && (ph[i].flags & ELF_EXECUTE) &&
            address - base >= ph[i].vaddr &&
            address - base - ph[i].vaddr < ph[i].memsz)
            return true;
    return false;
}

bool elf_append_initializers(const program_header_t *ph, unsigned count,
                                const user_space_t *space, uintptr_t base,
                                const dynamic_info_t *info,
                                dynlink_state_t *state)
{
    if (info->init_array_size % sizeof(uint32_t) ||
        info->init_array_size > DYNLINK_INIT_LIMIT * sizeof(uint32_t) ||
        (info->init_array_size && !info->init_array) ||
        (info->init_array && !info->init_array_size))
        return false;
    if (info->init) {
        uintptr_t address = base + info->init;
        if (!executable_library_address(ph, count, space, base, address) ||
            state->initializer_count == DYNLINK_INIT_LIMIT)
            return false;
        state->initializers[state->initializer_count++] = address;
    }
    if (!info->init_array_size)
        return true;
    if (!elf_dynamic_range(base, info->init_array, info->init_array_size) ||
        !mapped(space, base + info->init_array, info->init_array_size, false))
        return false;
    const uint32_t *array = (const uint32_t *)(base + info->init_array);
    for (unsigned i = 0; i < info->init_array_size / sizeof(*array); i++) {
        uintptr_t address = array[i];
        if (address == 0 || address == UINT32_MAX)
            continue;
        if (!executable_library_address(ph, count, space, base, address) ||
            state->initializer_count == DYNLINK_INIT_LIMIT)
            return false;
        state->initializers[state->initializer_count++] = address;
    }
    return true;
}

bool elf_append_finalizers(const program_header_t *ph, unsigned count,
                              const user_space_t *space, uintptr_t base,
                              const dynamic_info_t *info, unsigned slot,
                              dynlink_state_t *state)
{
    if (info->fini_array_size % sizeof(uint32_t) ||
        info->fini_array_size > DYNLINK_FINI_LIMIT * sizeof(uint32_t) ||
        (info->fini_array_size && !info->fini_array) ||
        (info->fini_array && !info->fini_array_size))
        return false;
    if (info->fini) {
        uintptr_t address = base + info->fini;
        if (!executable_library_address(ph, count, space, base, address) ||
            state->finalizer_count == DYNLINK_FINI_LIMIT)
            return false;
        state->finalizers[state->finalizer_count++] =
            (dynlink_finalizer_t){ address, (uint8_t)slot };
    }
    if (!info->fini_array_size)
        return true;
    if (!elf_dynamic_range(base, info->fini_array, info->fini_array_size) ||
        !mapped(space, base + info->fini_array, info->fini_array_size, false))
        return false;
    const uint32_t *array = (const uint32_t *)(base + info->fini_array);
    for (unsigned i = 0; i < info->fini_array_size / sizeof(*array); i++) {
        uintptr_t address = array[i];
        if (!address || address == UINT32_MAX)
            continue;
        if (!executable_library_address(ph, count, space, base, address) ||
            state->finalizer_count == DYNLINK_FINI_LIMIT)
            return false;
        state->finalizers[state->finalizer_count++] =
            (dynlink_finalizer_t){ address, (uint8_t)slot };
    }
    return true;
}

uintptr_t dynlink_next_initializer(dynlink_state_t *state)
{
    if (!state || state->next_initializer >= state->initializer_count)
        return 0;
    return state->initializers[state->next_initializer++];
}

uintptr_t dynlink_next_finalizer(dynlink_state_t *state)
{
    if (!state)
        return 0;
    while (state->finalizer_count) {
        dynlink_finalizer_t entry =
            state->finalizers[--state->finalizer_count];
        if (entry.address && (state->mask & (1u << entry.slot)))
            return entry.address;
    }
    return 0;
}
