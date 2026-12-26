#include "dynamic.h"

bool elf_read_dynamic(uintptr_t address, size_t bytes, dynamic_info_t *info)
{
    if (!bytes || bytes > 1024 || bytes % sizeof(dynamic_entry_t))
        return false;
    memset(info, 0, sizeof(*info));
    const dynamic_entry_t *entries = (const dynamic_entry_t *)address;
    for (unsigned i = 0; i < bytes / sizeof(*entries); i++) {
        switch (entries[i].tag) {
        case DT_NULL:
            return true;
        case DT_NEEDED:
            if (info->needed_count == LIB_LIMIT)
                return false;
            info->needed[info->needed_count++] = entries[i].value;
            break;
        case DT_STRTAB: info->strtab = entries[i].value; break;
        case DT_SONAME:
            if (info->soname || !entries[i].value)
                return false;
            info->soname = entries[i].value;
            break;
        case DT_STRSZ: info->strsz = entries[i].value; break;
        case DT_SYMTAB: info->symtab = entries[i].value; break;
        case DT_SYMENT: info->syment = entries[i].value; break;
        case DT_HASH: info->hash = entries[i].value; break;
        case DT_GNU_HASH: info->gnu_hash = entries[i].value; break;
        case DT_REL: info->rel = entries[i].value; break;
        case DT_RELSZ: info->relsz = entries[i].value; break;
        case DT_RELENT: info->relent = entries[i].value; break;
        case DT_JMPREL: info->jmprel = entries[i].value; break;
        case DT_PLTRELSZ: info->pltrelsz = entries[i].value; break;
        case DT_PLTREL: info->pltrel = entries[i].value; break;
        case DT_INIT: info->init = entries[i].value; break;
        case DT_INIT_ARRAY: info->init_array = entries[i].value; break;
        case DT_INIT_ARRAYSZ: info->init_array_size = entries[i].value; break;
        case DT_FINI: info->fini = entries[i].value; break;
        case DT_FINI_ARRAY: info->fini_array = entries[i].value; break;
        case DT_FINI_ARRAYSZ: info->fini_array_size = entries[i].value; break;
        case DT_VERSYM: info->versym = entries[i].value; break;
        case DT_VERDEF: info->verdef = entries[i].value; break;
        case DT_VERDEFNUM: info->verdefnum = entries[i].value; break;
        case DT_VERNEED: info->verneed = entries[i].value; break;
        case DT_VERNEEDNUM: info->verneednum = entries[i].value; break;
        case DT_RELA:
        case DT_TEXTREL:
        case DT_PREINIT_ARRAY:
        case DT_PREINIT_ARRAYSZ:
            return false;
        default:
            break;
        }
    }
    return false;
}

bool elf_string_at(const char *strings, uint32_t size, uint32_t offset,
                      const char **value)
{
    if (offset >= size)
        return false;
    for (uint32_t i = offset; i < size; i++)
        if (!strings[i]) {
            *value = strings + offset;
            return true;
        }
    return false;
}

bool elf_dynamic_range(uintptr_t base, uint32_t offset, size_t length)
{
    if (base) {
        uint32_t span = library_span(base);
        return offset < span && length <= span - offset;
    }
    return offset >= USER_BASE && offset < USER_BASE + 0x100000u &&
           length <= USER_BASE + 0x100000u - offset;
}
