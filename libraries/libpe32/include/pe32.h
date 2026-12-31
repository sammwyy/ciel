#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    PE32_OK, PE32_ERR_FORMAT, PE32_ERR_MACHINE, PE32_ERR_MEMORY,
    PE32_ERR_NO_RELOC, PE32_ERR_RELOC, PE32_ERR_IMPORT, PE32_ERR_SYMBOL,
    PE32_ERR_PROTECT
} pe32_error_t;

typedef struct {
    uint32_t rva, size;
} pe32_range_t;

typedef struct {
    uint8_t *base;
    uint32_t size, preferred, entry, headers, stack_reserve;
    unsigned count;
    bool dll, stripped;
    pe32_range_t imports, exports, relocs, resources;
    struct pe32_section *sections;
} pe32_image_t;

/* A NULL symbol selects an ordinal. Return zero to reject an import. */
typedef uintptr_t (*pe32_resolver_t)(void *ctx, const char *dll, const char *symbol,
                                     uint16_t ordinal);

/* The caller owns fd. Map, relocate once, bind imports, then protect.
 * Inspection only needs map and a non-writing visit to the imports. */
pe32_error_t pe32_map(pe32_image_t *image, int fd);
pe32_error_t pe32_relocate(pe32_image_t *image, uint32_t address);
pe32_error_t pe32_imports(pe32_image_t *image, pe32_resolver_t resolve, void *ctx, bool bind);
void *pe32_export(const pe32_image_t *image, const char *symbol, uint16_t ordinal);
/* Numeric type/name, then the first language. Bytes are borrowed from image. */
const void *pe32_resource(const pe32_image_t *image, unsigned type, unsigned id, unsigned *size);
pe32_error_t pe32_protect(pe32_image_t *image);
bool pe32_section_at(const pe32_image_t *image, uint32_t rva, pe32_range_t *range, uint32_t *flags);
void pe32_unmap(pe32_image_t *image);
const char *pe32_error(pe32_error_t error);
