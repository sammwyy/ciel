#include <pe32.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

enum { PAGE = 4096, EXECUTE = 0x20000000, WRITE = 0x80000000u };

typedef struct pe32_section {
    uint32_t rva, size, offset, raw, flags;
} section_t;

/* PE integers are little-endian; HIGHLOW operands need not be aligned. */
static uint16_t word(const uint8_t *p)
{
    return p[0] | p[1] << 8;
}

static uint32_t dword(const uint8_t *p)
{
    return word(p) | (uint32_t)word(p + 2) << 16;
}

static void put(uint8_t *p, uint32_t value)
{
    for (unsigned i = 0; i < 4; i++)
        p[i] = value >> (8 * i);
}

static bool read_at(int fd, uint32_t offset, uint8_t *p, uint32_t bytes)
{
    while (bytes) {
        ssize_t n = pread(fd, p, bytes, offset);
        if (n <= 0)
            return false;
        p += n;
        offset += n;
        bytes -= n;
    }
    return true;
}

static bool fits(uint32_t offset, uint32_t bytes, uint32_t limit)
{
    return offset <= limit && bytes <= limit - offset;
}

static bool power2(uint32_t n)
{
    return n && !(n & (n - 1));
}

/* Never let a table or string walk into padding or a protected gap. */
static uint32_t available(const pe32_image_t *im, uint32_t rva)
{
    for (unsigned i = 0; i < im->count; i++) {
        const section_t *s = &im->sections[i];
        if (rva >= s->rva && rva - s->rva < s->size)
            return s->size - (rva - s->rva);
    }
    return 0;
}

static const char *string_at(const pe32_image_t *im, uint32_t rva, unsigned skip)
{
    uint32_t bytes = available(im, rva);
    if (bytes <= skip)
        return NULL;
    const char *p = (const char *)im->base + rva + skip;
    bytes -= skip;
    return *p && memchr(p, 0, bytes < 4096 ? bytes : 4096) ? p : NULL;
}

static pe32_error_t headers(pe32_image_t *im, int fd, uint32_t length)
{
    uint8_t dos[64], coff[24], opt[224];
    if (!read_at(fd, 0, dos, sizeof(dos)) || word(dos) != 0x5a4d)
        return PE32_ERR_FORMAT;
    uint32_t nt = dword(dos + 60);
    if (nt < sizeof(dos) || !fits(nt, sizeof(coff), length) ||
        !read_at(fd, nt, coff, sizeof(coff)) || dword(coff) != 0x4550)
        return PE32_ERR_FORMAT;
    uint32_t at = nt + sizeof(coff), bytes = word(coff + 20);
    uint16_t flags = word(coff + 22);
    im->count = word(coff + 6);
    if (!(flags & 2) || !im->count || im->count > 96 || bytes < 96 ||
        bytes > sizeof(opt) || !fits(at, bytes, length) || !read_at(fd, at, opt, bytes))
        return PE32_ERR_FORMAT;
    if (word(coff + 4) != 0x14c || word(opt) != 0x10b)
        return PE32_ERR_MACHINE;
    im->dll = !!(flags & 0x2000);
    im->stripped = flags & 1;
    im->entry = dword(opt + 16);
    im->preferred = dword(opt + 28);
    im->size = dword(opt + 56);
    im->headers = dword(opt + 60);
    im->stack_reserve = dword(opt + 72);
    uint32_t align = dword(opt + 32), file = dword(opt + 36), dirs = dword(opt + 92);
    at += bytes;
    if (!power2(file) || file < 512 || file > 65536 || !power2(align) ||
        align < PAGE || align < file || im->preferred % 65536 || !im->size ||
        im->size > 64u * 1024 * 1024 || im->size % align ||
        im->preferred > UINT32_MAX - (im->size - 1) || im->headers % file ||
        im->headers > length || im->headers > im->size ||
        !fits(at, im->count * 40, im->headers) || dirs > (bytes - 96) / 8)
        return PE32_ERR_FORMAT;

    im->sections = calloc(im->count, sizeof(section_t));
    if (!im->sections)
        return PE32_ERR_MEMORY;
    uint32_t end = im->headers;
    bool entry = im->dll && !im->entry;
    for (unsigned i = 0; i < im->count; i++, at += 40) {
        uint8_t raw[40];
        if (!read_at(fd, at, raw, sizeof(raw)))
            return PE32_ERR_FORMAT;
        section_t *s = &im->sections[i];
        s->rva = dword(raw + 12);
        s->raw = dword(raw + 16);
        s->offset = dword(raw + 20);
        s->flags = dword(raw + 36);
        uint32_t virt = dword(raw + 8);
        s->size = virt > s->raw ? virt : s->raw;
        if (!s->size || s->rva < end || s->rva % align || !fits(s->rva, s->size, im->size) ||
            (s->raw && (s->offset < im->headers || s->offset % file || s->raw % file ||
                        !fits(s->offset, s->raw, length))))
            return PE32_ERR_FORMAT;
        for (unsigned j = 0; s->raw && j < i; j++) {
            const section_t *prev = &im->sections[j];
            if (prev->raw && s->offset < prev->offset + prev->raw &&
                prev->offset < s->offset + s->raw)
                return PE32_ERR_FORMAT;
        }
        end = s->rva + s->size;
        if ((s->flags & EXECUTE) && im->entry >= s->rva && im->entry - s->rva < s->raw)
            entry = true;
    }
    if (!entry)
        return PE32_ERR_FORMAT;
    for (unsigned i = 0; i < dirs; i++) {
        pe32_range_t d = {dword(opt + 96 + 8*i), dword(opt + 100 + 8*i)};
        if (!d.size)
            continue;
        /* The certificate table alone uses file offsets rather than RVAs. */
        if (i == 4 ? !fits(d.rva, d.size, length) : available(im, d.rva) < d.size)
            return PE32_ERR_FORMAT;
        if (i == 0) im->exports = d;
        if (i == 1) im->imports = d;
        if (i == 2) im->resources = d;
        if (i == 5) im->relocs = d;
    }
    return PE32_OK;
}

void pe32_unmap(pe32_image_t *im)
{
    if (im->base)
        munmap(im->base, im->size);
    free(im->sections);
    *im = (pe32_image_t){0};
}

pe32_error_t pe32_map(pe32_image_t *im, int fd)
{
    struct stat st;
    *im = (pe32_image_t){0};
    if (fstat(fd, &st) || st.st_size <= 0 || st.st_size > UINT32_MAX)
        return PE32_ERR_FORMAT;
    pe32_error_t error = headers(im, fd, st.st_size);
    if (error)
        goto fail;
    /* Zero-filled anonymous pages supply the virtual tails and .bss.
     * Populate up front so a budget failure returns to the loader. */
    void *base = mmap(NULL, im->size, PROT_READ | PROT_WRITE,
                      MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE, -1, 0);
    if (base == MAP_FAILED) {
        error = PE32_ERR_MEMORY;
        goto fail;
    }
    im->base = base;
    error = PE32_ERR_FORMAT;
    if (!read_at(fd, 0, base, im->headers))
        goto fail;
    for (unsigned i = 0; i < im->count; i++) {
        const section_t *s = &im->sections[i];
        if (!read_at(fd, s->offset, im->base + s->rva, s->raw))
            goto fail;
    }
    return PE32_OK;
fail:
    pe32_unmap(im);
    return error;
}

pe32_error_t pe32_relocate(pe32_image_t *im, uint32_t address)
{
    uint32_t delta = address - im->preferred;
    pe32_range_t dir = im->relocs;
    if (!delta)
        return PE32_OK;
    if (!dir.size || im->stripped)
        return PE32_ERR_NO_RELOC;
    for (uint32_t off = 0; off < dir.size;) {
        if (dir.size - off < 8)
            return PE32_ERR_RELOC;
        const uint8_t *block = im->base + dir.rva + off;
        uint32_t page = dword(block), size = dword(block + 4);
        if (page % PAGE || page >= im->size || size < 8 || size % 2 || size > dir.size - off)
            return PE32_ERR_RELOC;
        for (unsigned i = 8; i < size; i += 2) {
            uint16_t fix = word(block + i);
            unsigned type = fix >> 12;
            if (!type)
                continue;
            uint32_t target = page + (fix & 4095);
            if (type != 3 || available(im, target) < 4 ||
                (target < dir.rva + dir.size && target + 4 > dir.rva))
                return PE32_ERR_RELOC;
            put(im->base + target, dword(im->base + target) + delta);
        }
        off += size;
    }
    return PE32_OK;
}

pe32_error_t pe32_imports(pe32_image_t *im, pe32_resolver_t resolve, void *ctx, bool bind)
{
    pe32_range_t dir = im->imports;
    if (!dir.size)
        return PE32_OK;
    unsigned budget = 65536;
    for (unsigned off = 0; fits(off, 20, dir.size); off += 20) {
        const uint8_t *d = im->base + dir.rva + off;
        uint32_t lookup = dword(d), name = dword(d + 12), iat = dword(d + 16);
        if (!(lookup | dword(d + 4) | dword(d + 8) | name | iat))
            return PE32_OK;
        if (!lookup)
            lookup = iat;
        if (!string_at(im, name, 0) || lookup % 4 || iat % 4)
            return PE32_ERR_IMPORT;
        for (;; lookup += 4, iat += 4) {
            if (!budget-- || available(im, lookup) < 4 || available(im, iat) < 4)
                return PE32_ERR_IMPORT;
            uint32_t thunk = dword(im->base + lookup);
            if (!thunk)
                break;
            const char *sym = NULL;
            uint16_t ordinal = 0;
            if (thunk & 0x80000000u) {
                if (thunk & 0x7fff0000)
                    return PE32_ERR_IMPORT;
                ordinal = thunk;
            } else if (!(sym = string_at(im, thunk, 2)))
                return PE32_ERR_IMPORT;
            /* An earlier IAT write may alias a malformed name. */
            const char *dll = string_at(im, name, 0);
            if (!dll)
                return PE32_ERR_IMPORT;
            uintptr_t address = resolve(ctx, dll, sym, ordinal);
            if (!address || (bind && address > UINT32_MAX))
                return PE32_ERR_SYMBOL;
            if (bind)
                put(im->base + iat, address);
        }
    }
    return PE32_ERR_IMPORT;
}

void *pe32_export(const pe32_image_t *im, const char *symbol, uint16_t ordinal)
{
    pe32_range_t dir = im->exports;
    if (dir.size < 40)
        return NULL;
    const uint8_t *d = im->base + dir.rva;
    uint32_t count = dword(d + 20), names = dword(d + 24), table = dword(d + 28);
    uint32_t strings = dword(d + 32), ords = dword(d + 36);
    if (count > available(im, table) / 4 || names > available(im, strings) / 4 ||
        names > available(im, ords) / 2)
        return NULL;
    uint32_t index = count;
    if (symbol) {
        for (unsigned i = 0; i < names; i++) {
            const char *name = string_at(im, dword(im->base + strings + 4*i), 0);
            if (!name)
                return NULL;
            if (!strcmp(name, symbol)) {
                index = word(im->base + ords + 2*i);
                break;
            }
        }
    } else if (ordinal >= dword(d + 16))
        index = ordinal - dword(d + 16);
    if (index >= count)
        return NULL;
    uint32_t rva = dword(im->base + table + index * 4);
    /* An RVA inside the export directory is a forwarder, not callable code. */
    if (!available(im, rva) || (rva >= dir.rva && rva - dir.rva < dir.size))
        return NULL;
    return im->base + rva;
}

const void *pe32_resource(const pe32_image_t *im, unsigned type, unsigned id, unsigned *size)
{
    pe32_range_t table = im->resources;
    if (type > 65535 || id > 65535 || !table.size || !size)
        return NULL;
    const uint8_t *base = im->base + table.rva;
    uint32_t offset = 0;
    for (unsigned level = 0; level < 3; level++) {
        if (!fits(offset, 16, table.size))
            return NULL;
        unsigned named = word(base + offset + 12), ids = word(base + offset + 14);
        offset += 16;
        if (!fits(offset, 8 * (named + ids), table.size))
            return NULL;
        unsigned i = named;
        while (i < named + ids && level != 2 &&
               dword(base + offset + i*8) != (level ? id : type))
            i++;
        if (i == named + ids)
            return NULL;
        uint32_t next = dword(base + offset + i*8 + 4);
        if ((next >> 31) != (level < 2))
            return NULL;
        offset = next & 0x7fffffff;
    }
    if (!fits(offset, 16, table.size))
        return NULL;
    uint32_t rva = dword(base + offset), length = dword(base + offset + 4);
    if (!length || length > available(im, rva))
        return NULL;
    *size = length;
    return im->base + rva;
}

bool pe32_section_at(const pe32_image_t *im, uint32_t rva, pe32_range_t *range, uint32_t *flags)
{
    for (unsigned i = 0; i < im->count; i++) {
        const section_t *s = &im->sections[i];
        if (rva - s->rva < s->size) {
            *range = (pe32_range_t){s->rva, s->size};
            *flags = s->flags;
            return true;
        }
    }
    return false;
}

pe32_error_t pe32_protect(pe32_image_t *im)
{
    if (mprotect(im->base, im->size, PROT_NONE) || mprotect(im->base, im->headers, PROT_READ))
        return PE32_ERR_PROTECT;
    for (unsigned i = 0; i < im->count; i++) {
        const section_t *s = &im->sections[i];
        int prot = PROT_READ | (s->flags & WRITE ? PROT_WRITE : 0);
        if (mprotect(im->base + s->rva, s->size, prot))
            return PE32_ERR_PROTECT;
    }
    return PE32_OK;
}

const char *pe32_error(pe32_error_t error)
{
    static const char *const messages[] = {
        "OK", "invalid PE32 image", "expected PE32 i386", "not enough mapping space",
        "relocatable PE32 required (missing base relocations)",
        "invalid or unsupported base relocation", "invalid import table",
        "unresolved import", "cannot protect image"
    };
    return (unsigned)error < sizeof(messages) / sizeof(*messages) ? messages[error] : "PE32 error";
}
