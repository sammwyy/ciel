#include "dynamic.h"

static uint32_t elf_version_hash(const char *name)
{
    uint32_t hash = 0;
    while (*name) {
        hash = (hash << 4) + (uint8_t)*name++;
        uint32_t high = hash & 0xf0000000u;
        if (high)
            hash ^= high >> 24;
        hash &= ~high;
    }
    return hash;
}

static bool version_record(const user_space_t *space, uintptr_t base,
                           uint32_t offset, size_t length)
{
    return elf_dynamic_range(base, offset, length) &&
           mapped(space, base + offset, length, false);
}

bool elf_read_versions(const dynamic_info_t *info,
                          const user_space_t *space, uintptr_t base,
                          const symbol_t *symbols, uint32_t count,
                          version_info_t *versions)
{
    memset(versions, 0, sizeof(*versions));
    if (!info->versym)
        return !info->verdef && !info->verdefnum &&
               !info->verneed && !info->verneednum;
    if ((info->verdef != 0) != (info->verdefnum != 0) ||
        (info->verneed != 0) != (info->verneednum != 0) ||
        info->verdefnum > 16 || info->verneednum > 16 ||
        !version_record(space, base, info->versym,
                        count * sizeof(uint16_t)))
        return false;
    versions->symbols = (const uint16_t *)(base + info->versym);
    const char *strings = (const char *)(base + info->strtab);
    uint32_t offset = info->verdef;
    for (unsigned i = 0; i < info->verdefnum; i++) {
        if (!version_record(space, base, offset,
                            sizeof(version_definition_t)))
            return false;
        const version_definition_t *record =
            (const version_definition_t *)(base + offset);
        if (record->version != 1 || !record->index ||
            record->index >= 0x8000 || !record->count ||
            record->count > 16 || record->aux <
            sizeof(version_definition_t) || record->aux > 4096)
            return false;
        for (unsigned j = 0; j < versions->definition_count; j++)
            if (versions->definitions[j].index == record->index)
                return false;
        uint32_t aux = offset + record->aux;
        const char *name = NULL;
        for (unsigned j = 0; j < record->count; j++) {
            if (!version_record(space, base, aux,
                                sizeof(version_definition_aux_t)))
                return false;
            const version_definition_aux_t *entry =
                (const version_definition_aux_t *)(base + aux);
            const char *part;
            if (!elf_string_at(strings, info->strsz, entry->name, &part) ||
                !*part || (j + 1 < record->count &&
                           (entry->next < sizeof(*entry) ||
                            entry->next > 4096)))
                return false;
            if (!j)
                name = part;
            if (j + 1 < record->count)
                aux += entry->next;
        }
        if (elf_version_hash(name) != record->hash)
            return false;
        versions->definitions[versions->definition_count].index =
            record->index;
        versions->definitions[versions->definition_count++].name = name;
        if (i + 1 < info->verdefnum) {
            if (record->next < sizeof(*record) || record->next > 4096)
                return false;
            offset += record->next;
        } else if (record->next)
            return false;
    }
    offset = info->verneed;
    for (unsigned i = 0; i < info->verneednum; i++) {
        if (!version_record(space, base, offset,
                            sizeof(version_requirement_t)))
            return false;
        const version_requirement_t *record =
            (const version_requirement_t *)(base + offset);
        const char *file;
        if (record->version != 1 || !record->count ||
            record->count > 16 || record->aux <
            sizeof(version_requirement_t) || record->aux > 4096 ||
            !elf_string_at(strings, info->strsz, record->file, &file) ||
            !valid_library_name(file))
            return false;
        uint32_t aux = offset + record->aux;
        for (unsigned j = 0; j < record->count; j++) {
            if (!version_record(space, base, aux,
                                sizeof(version_requirement_aux_t)) ||
                versions->requirement_count == 16)
                return false;
            const version_requirement_aux_t *entry =
                (const version_requirement_aux_t *)(base + aux);
            const char *name;
            uint16_t index = entry->index & 0x7fffu;
            if (index < 2 || entry->flags ||
                !elf_string_at(strings, info->strsz, entry->name, &name) ||
                !*name || elf_version_hash(name) != entry->hash ||
                (j + 1 < record->count &&
                 (entry->next < sizeof(*entry) || entry->next > 4096)))
                return false;
            for (unsigned k = 0; k < versions->requirement_count; k++)
                if (versions->requirements[k].index == index)
                    return false;
            unsigned next = versions->requirement_count++;
            versions->requirements[next].index = index;
            versions->requirements[next].name = name;
            versions->requirements[next].file = file;
            if (j + 1 < record->count)
                aux += entry->next;
        }
        if (i + 1 < info->verneednum) {
            if (record->next < sizeof(*record) || record->next > 4096)
                return false;
            offset += record->next;
        } else if (record->next)
            return false;
    }
    for (uint32_t i = 0; i < count; i++) {
        uint16_t index = versions->symbols[i] & 0x7fffu;
        if (index < 2)
            continue;
        bool found = false;
        if (symbols[i].section) {
            for (unsigned j = 0; j < versions->definition_count; j++)
                if (versions->definitions[j].index == index)
                    found = true;
        } else {
            for (unsigned j = 0; j < versions->requirement_count; j++)
                if (versions->requirements[j].index == index)
                    found = true;
        }
        if (!found)
            return false;
    }
    return true;
}

const char *elf_required_version(const version_info_t *versions,
                                    uint32_t index, const char **file)
{
    *file = NULL;
    if (!versions->symbols || (versions->symbols[index] & 0x7fffu) < 2)
        return NULL;
    uint16_t version = versions->symbols[index] & 0x7fffu;
    for (unsigned i = 0; i < versions->requirement_count; i++)
        if (versions->requirements[i].index == version) {
            *file = versions->requirements[i].file;
            return versions->requirements[i].name;
        }
    return NULL;
}

bool elf_version_matches(const version_info_t *versions, uint32_t index,
                            const char *requested)
{
    if (!versions->symbols)
        return !requested;
    uint16_t number = versions->symbols[index] & 0x7fffu;
    if (!requested)
        return number != 0 && !(versions->symbols[index] & 0x8000u);
    for (unsigned i = 0; i < versions->definition_count; i++)
        if (versions->definitions[i].index == number &&
            !strcmp(versions->definitions[i].name, requested))
            return true;
    return false;
}
