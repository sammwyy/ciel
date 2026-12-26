#ifndef CIEL_ELF_INTERNAL_H
#define CIEL_ELF_INTERNAL_H
#include <ciel/dynlink.h>
#include <ciel/fs.h>
#include <ciel/heap.h>
#include <ciel/kernel.h>
#include <ciel/mm.h>
#include <ciel/string.h>
#include <ciel/storage.h>

#define LIB_START (USER_BASE + 0x100000u)
#define LIB_END USER_TLS_BASE
#define LIB_MAX_SPAN (LIB_END - LIB_START)
#define LIB_LIMIT DYNLINK_LIBRARY_LIMIT
#define ELF_LOAD 1u
#define ELF_DYNAMIC 2u
#define ELF_INTERP 3u
#define ELF_TLS 7u
#define ELF_EXEC 2u
#define ELF_DYN 3u
#define ELF_MACHINE_386 3u
#define ELF_WRITE 2u
#define ELF_EXECUTE 1u
#define DT_NULL 0
#define DT_NEEDED 1
#define DT_PLTRELSZ 2
#define DT_HASH 4
#define DT_STRTAB 5
#define DT_SYMTAB 6
#define DT_RELA 7
#define DT_INIT 12
#define DT_SONAME 14
#define DT_FINI 13
#define DT_STRSZ 10
#define DT_SYMENT 11
#define DT_REL 17
#define DT_RELSZ 18
#define DT_RELENT 19
#define DT_PLTREL 20
#define DT_TEXTREL 22
#define DT_JMPREL 23
#define DT_INIT_ARRAY 25
#define DT_FINI_ARRAY 26
#define DT_INIT_ARRAYSZ 27
#define DT_FINI_ARRAYSZ 28
#define DT_PREINIT_ARRAY 32
#define DT_PREINIT_ARRAYSZ 33
#define DT_GNU_HASH 0x6ffffef5
#define DT_VERSYM 0x6ffffff0
#define DT_VERDEF 0x6ffffffc
#define DT_VERDEFNUM 0x6ffffffd
#define DT_VERNEED 0x6ffffffe
#define DT_VERNEEDNUM 0x6fffffff
#define R_386_32 1u
#define R_386_GLOB_DAT 6u
#define R_386_JUMP_SLOT 7u
#define R_386_RELATIVE 8u
#define R_386_TLS_TPOFF 14u
#define R_386_TLS_DTPMOD32 35u
#define R_386_TLS_DTPOFF32 36u
#define STT_TLS 6u

typedef struct PACKED {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} elf_header_t;

typedef struct PACKED {
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
} program_header_t;

typedef struct PACKED {
    int32_t tag;
    uint32_t value;
} dynamic_entry_t;

typedef struct PACKED {
    uint32_t name, value, size;
    uint8_t info, other;
    uint16_t section;
} symbol_t;

typedef struct PACKED {
    uint32_t offset, info;
} relocation_t;

typedef struct PACKED {
    uint16_t version, flags, index, count;
    uint32_t hash, aux, next;
} version_definition_t;

typedef struct PACKED {
    uint32_t name, next;
} version_definition_aux_t;

typedef struct PACKED {
    uint16_t version, count;
    uint32_t file, aux, next;
} version_requirement_t;

typedef struct PACKED {
    uint32_t hash;
    uint16_t flags, index;
    uint32_t name, next;
} version_requirement_aux_t;

typedef struct {
    fs_node_t *file;
    elf_header_t *header;
    uint32_t revision;
    unsigned users;
    uintptr_t base;
    uint32_t span;
    void **frames;
    bool ready;
} shared_library_t;

extern shared_library_t *libraries;
bool valid_library_name(const char *name);
bool valid_image(const void *image, size_t size, uint16_t type,
                        const elf_header_t **header_out);
const program_header_t *programs(const void *image,
                                        const elf_header_t *header);
bool mapped(const user_space_t *space, uintptr_t address,
                   size_t size, bool writable);
bool load_tls(const void *image, const elf_header_t *header,
                     const user_space_t *space, unsigned slot,
                     dynlink_state_t *state);
bool load_library(shared_library_t *library, user_space_t *space);
int library_slot(const char *name, const dynlink_state_t *state);
uint32_t library_span(uintptr_t base);
void release_mask(uint32_t mask);

#endif
