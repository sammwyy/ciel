#include "internal.h"
#include <ciel/fs/catalog.h>

static const char *const runtime_names[] = {
#include "runtime.h"
};

shared_library_t *libraries;
static unsigned idle_clock;

uint32_t library_span(uintptr_t base)
{
    for (unsigned i = 0; libraries && i < LIB_LIMIT; i++)
        if (libraries[i].file && libraries[i].base == base)
            return libraries[i].span;
    return 0;
}

bool valid_image(const void *image, size_t size, uint16_t type,
                 const elf_header_t **header_out)
{
    if (!image || size < sizeof(elf_header_t))
        return false;
    const elf_header_t *header = image;
    if (memcmp(header->ident, "\177ELF", 4) ||
        header->ident[4] != 1 || header->ident[5] != 1 ||
        header->ident[6] != 1 || header->version != 1 ||
        header->ehsize != sizeof(*header) ||
        header->type != type || header->machine != ELF_MACHINE_386 ||
        header->phentsize != sizeof(program_header_t) ||
        !header->phnum || header->phnum > 16 ||
        header->phoff > size ||
        header->phnum > (size - header->phoff) / sizeof(program_header_t))
        return false;
    *header_out = header;
    return true;
}

const program_header_t *programs(const void *image, const elf_header_t *header)
{
    return (const program_header_t *)((const uint8_t *)image + header->phoff);
}

bool mapped(const user_space_t *space, uintptr_t address, size_t size, bool writable)
{
    if (!size || address < USER_BASE || address >= USER_REGION_END ||
        size > USER_REGION_END - address)
        return false;
    uintptr_t last = address + size - 1;
    for (uintptr_t page = address & ~(uintptr_t)(PAGE_SIZE - 1);
         page <= last; page += PAGE_SIZE) {
        uint32_t pte = space->table[(page - USER_BASE) / PAGE_SIZE];
        if ((pte & (writable ? 7u : 5u)) != (writable ? 7u : 5u))
            return false;
    }
    return true;
}

static bool shared_segments_valid(const void *image, uint64_t size,
                                  const elf_header_t *header,
                                  uint32_t *span_out)
{
    const program_header_t *ph = programs(image, header);
    unsigned pages = 0;
    unsigned tls_count = 0;
    uint32_t end = 0;
    for (unsigned i = 0; i < header->phnum; i++) {
        if (ph[i].type == ELF_INTERP)
            return false;
        if (ph[i].type == ELF_TLS) {
            uint32_t alignment = ph[i].align;
            if (++tls_count > 1 || !ph[i].memsz ||
                ph[i].memsz > PAGE_SIZE ||
                ph[i].filesz > ph[i].memsz ||
                ph[i].offset > size ||
                ph[i].filesz > size - ph[i].offset ||
                !alignment || alignment > PAGE_SIZE ||
                (alignment & (alignment - 1)))
                return false;
        }
        if (ph[i].type != ELF_LOAD)
            continue;
        if (ph[i].filesz > ph[i].memsz ||
            (ph[i].align > 1 && ((ph[i].align & (ph[i].align - 1)) ||
             ((ph[i].vaddr ^ ph[i].offset) & (ph[i].align - 1)))))
            return false;
        if (!ph[i].memsz)
            continue;
        if (ph[i].offset > size || ph[i].filesz > size - ph[i].offset ||
            ph[i].vaddr >= LIB_MAX_SPAN ||
            ph[i].memsz > LIB_MAX_SPAN - ph[i].vaddr ||
            (ph[i].flags & (ELF_WRITE | ELF_EXECUTE)) ==
                (ELF_WRITE | ELF_EXECUTE) ||
            (ph[i].offset & (PAGE_SIZE - 1)) !=
                (ph[i].vaddr & (PAGE_SIZE - 1)))
            return false;
        uintptr_t first = ph[i].vaddr / PAGE_SIZE;
        uintptr_t last = (ph[i].vaddr + ph[i].memsz - 1) / PAGE_SIZE;
        if (last + 1 > end)
            end = last + 1;
        pages += (unsigned)(last - first + 1);
        for (unsigned j = 0; j < i; j++)
            if (ph[j].type == ELF_LOAD && ph[j].memsz &&
                first <= (ph[j].vaddr + ph[j].memsz - 1) / PAGE_SIZE &&
                ph[j].vaddr / PAGE_SIZE <= last)
                return false;
    }
    *span_out = end * PAGE_SIZE;
    return pages != 0;
}

static bool initialize_tls(unsigned slot, const program_header_t *ph, uintptr_t top,
                           unsigned end, unsigned id)
{
    uintptr_t block = top - end;
    if (ph->filesz && !fs_read_at(libraries[slot].file, ph->offset, (void *)block, ph->filesz))
        return false;
    memset((void *)(block + ph->filesz), 0, ph->memsz - ph->filesz);
    ((uint32_t *)top)[CIEL_TLS_BASE_WORD(id)] = block;
    ((uint32_t *)top)[CIEL_TLS_SIZE_WORD(id)] = ph->memsz;
    return true;
}

bool dynlink_worker_tls(const dynlink_state_t *state, uintptr_t top)
{
    for (unsigned i = 0; i < LIB_LIMIT; i++) {
        if (!state->tls_id[i])
            continue;
        /* New workers use the same negative offsets, never the creator's
         * mutated data. The containing page was checked by thread_create. */
        if (top % PAGE_SIZE != USER_TLS_LIMIT)
            return false;
        const elf_header_t *h = libraries[i].header;
        const program_header_t *ph = programs(h, h);
        for (unsigned j = 0; j < h->phnum; j++)
            if (ph[j].type == ELF_TLS &&
                !initialize_tls(i, &ph[j], top, state->tls_end[i], state->tls_id[i] - 1))
                return false;
    }
    return true;
}

bool load_tls(const void *image, const elf_header_t *header,
              const user_space_t *space, unsigned slot, dynlink_state_t *state)
{
    const program_header_t *ph = programs(image, header);
    for (unsigned i = 0; i < header->phnum; i++) {
        if (ph[i].type != ELF_TLS)
            continue;
        bool template_loaded = false;
        for (unsigned j = 0; j < header->phnum; j++)
            if (ph[j].type == ELF_LOAD && (ph[j].flags & ELF_WRITE) &&
                ph[i].vaddr >= ph[j].vaddr &&
                ph[i].filesz <= ph[j].filesz &&
                ph[i].vaddr - ph[j].vaddr <=
                    ph[j].filesz - ph[i].filesz)
                template_loaded = true;
        if (!template_loaded)
            return false;
        uint32_t alignment = ph[i].align;
        unsigned used = 0;
        for (unsigned j = 0; j < LIB_LIMIT; j++)
            if (state->tls_id[j])
                used |= 1u << (state->tls_id[j] - 1);
        unsigned id = 0;
        while (id < CIEL_TLS_MODULES && (used & (1u << id)))
            id++;
        if (id == CIEL_TLS_MODULES)
            return false;
        /* Reuse holes left by dlclose, without moving live TLS blocks. */
        uint32_t end = ALIGN_UP(ph[i].memsz, alignment);
        for (unsigned j = 0; j < LIB_LIMIT; j++) {
            if (state->tls_size[j] && end - ph[i].memsz < state->tls_end[j] &&
                end > (unsigned)(state->tls_end[j] - state->tls_size[j])) {
                end = ALIGN_UP(state->tls_end[j] + ph[i].memsz, alignment);
                j = (unsigned)-1;
            }
        }
        if (end > USER_TLS_LIMIT ||
            !mapped(space, USER_TLS_TOP - end, ph[i].memsz, true))
            return false;
        if (!initialize_tls(slot, &ph[i], USER_TLS_TOP, end, id))
            return false;
        state->tls_id[slot] = id + 1;
        state->tls_end[slot] = end;
        state->tls_size[slot] = ph[i].memsz;
        return true;
    }
    return true;
}

static void discard_frames(shared_library_t *library)
{
    for (unsigned i = 0; library->frames &&
                         i < library->span / PAGE_SIZE; i++) {
        if (library->frames[i])
            pmm_free_frame(library->frames[i]);
    }
    kfree(library->frames);
    library->frames = NULL;
}

static bool cache_readonly(shared_library_t *library)
{
    const elf_header_t *header = library->header;
    uint32_t span = library->span;
    library->frames = kcalloc(span / PAGE_SIZE, sizeof(*library->frames));
    if (!library->frames)
        return false;
    const program_header_t *ph = programs(header, header);
    for (unsigned i = 0; i < header->phnum; i++) {
        if (ph[i].type != ELF_LOAD || !ph[i].memsz ||
            (ph[i].flags & ELF_WRITE))
            continue;
        for (uint32_t page = ph[i].vaddr / PAGE_SIZE;
             page <= (ph[i].vaddr + ph[i].memsz - 1) / PAGE_SIZE; page++) {
            library->frames[page] = pmm_alloc_frame();
            if (!library->frames[page]) {
                discard_frames(library);
                return false;
            }
            memset(library->frames[page], 0, PAGE_SIZE);
        }
        uint32_t copied = 0;
        while (copied < ph[i].filesz) {
            uint32_t address = ph[i].vaddr + copied;
            uint32_t count = PAGE_SIZE - address % PAGE_SIZE;
            /* Adjacent frames can share one bounded optical read. Never
             * require contiguous allocation on fragmented machines. */
            while (count < 16384 && count < ph[i].filesz - copied) {
                unsigned next = (address + count) / PAGE_SIZE;
                if ((uintptr_t)library->frames[next] !=
                    (uintptr_t)library->frames[next - 1] + PAGE_SIZE)
                    break;
                count += PAGE_SIZE;
            }
            if (count > ph[i].filesz - copied)
                count = ph[i].filesz - copied;
            if (!fs_read_at(library->file, (uint64_t)ph[i].offset + copied,
                            (uint8_t *)library->frames[address / PAGE_SIZE] +
                            address % PAGE_SIZE, count)) {
                discard_frames(library);
                return false;
            }
            copied += count;
        }
    }
    library->ready = true;
    return true;
}

bool load_library(shared_library_t *library, user_space_t *space)
{
    const fs_node_t *file = library->file;
    const elf_header_t *header = library->header;
    const program_header_t *ph = programs(header, header);
    /* Reject over-budget loads before populating the global code cache. */
    unsigned room = (space->budget - user_space_used(space)) / PAGE_SIZE;
    unsigned need = 0;
    for (unsigned i = 0; i < header->phnum; i++) {
        if (ph[i].type != ELF_LOAD || !ph[i].memsz)
            continue;
        unsigned pages = (ph[i].vaddr + ph[i].memsz - 1) / PAGE_SIZE - ph[i].vaddr / PAGE_SIZE + 1;
        if (pages > room)
            return false;
        room -= pages;
        if (!library->ready || (ph[i].flags & ELF_WRITE))
            need += pages;
    }
    if (need && pmm_free_bytes() < need * PAGE_SIZE + 128 * 1024)
        return false;
    if (!library->ready) {
        if (!cache_readonly(library))
            return false;
        klog("[ld  ] cached %s read-only pages\n", file->name);
    } else {
        klog("[ld  ] reused %s read-only pages\n", file->name);
    }
    for (unsigned i = 0; i < header->phnum; i++) {
        if (ph[i].type != ELF_LOAD || !ph[i].memsz)
            continue;
        for (uint32_t page = ph[i].vaddr / PAGE_SIZE;
             page <= (ph[i].vaddr + ph[i].memsz - 1) / PAGE_SIZE; page++) {
            uintptr_t address = library->base + page * PAGE_SIZE;
            bool ok = (ph[i].flags & ELF_WRITE) ?
                      user_space_map(space, address) :
                      user_space_map_shared(space, address,
                                            library->frames[page], false);
            if (!ok)
                return false;
        }
        if ((ph[i].flags & ELF_WRITE) &&
            !fs_read_at(file, ph[i].offset, (void *)(library->base + ph[i].vaddr),
                        ph[i].filesz))
            return false;
    }
    return true;
}

static bool runtime_name(const char *name, size_t stem)
{
    for (unsigned i = 0; i < ARRAY_SIZE(runtime_names); i++)
        if (strlen(runtime_names[i]) == stem && !strncmp(name, runtime_names[i], stem))
            return true;
    return false;
}

static bool component(const char *start, const char *end)
{
    if (start == end)
        return false;
    for (; start < end; start++) {
        char ch = *start;
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
              (ch >= '0' && ch <= '9') || ch == '-' || ch == '_'))
            return false;
    }
    return true;
}

bool valid_library_name(const char *name)
{
    if (strlen(name) >= FS_NAME_MAX)
        return false;
    const char *slash = strchr(name, '/');
    if (slash) {
        if (!component(name, slash))
            return false;
        name = slash + 1;
    }
    const char *suffix = strchr(name, '.');
    if (strncmp(name, "lib", 3) || !suffix || !component(name + 3, suffix) ||
        strncmp(suffix, ".so", 3) || (slash && runtime_name(name, suffix - name)))
        return false;
    if (suffix[3]) {
        if (suffix[3] != '.' || suffix[4] < '1' || suffix[4] > '9')
            return false;
        for (const char *p = suffix + 5; *p; p++)
            if (*p < '0' || *p > '9')
                return false;
    }
    return true;
}

static void forget(shared_library_t *library)
{
    discard_frames(library);
    library->file->pins--;
    fs_drop(library->file);
    kfree(library->header);
    *library = (shared_library_t){0};
}

unsigned dynlink_pages(bool active)
{
    unsigned pages = 0;
    for (unsigned i = 0; libraries && i < LIB_LIMIT; i++) {
        const shared_library_t *lib = &libraries[i];
        if (lib->frames && (lib->users != 0) == active)
            for (unsigned j = 0; j < lib->span / PAGE_SIZE; j++)
                pages += lib->frames[j] != NULL;
    }
    return pages;
}

unsigned dynlink_mapped_pages(void)
{
    unsigned total = 0;
    for (unsigned i = 0; libraries && i < LIB_LIMIT; i++) {
        const shared_library_t *lib = &libraries[i];
        if (!lib->frames || !lib->users)
            continue;
        unsigned pages = 0;
        for (unsigned j = 0; j < lib->span / PAGE_SIZE; j++)
            pages += lib->frames[j] != NULL;
        total += pages * lib->users;
    }
    return total;
}

unsigned dynlink_library_count(void)
{
    unsigned count = 0;
    for (unsigned i = 0; libraries && i < LIB_LIMIT; i++)
        if (libraries[i].frames)
            count++;
    return count;
}

void dynlink_reclaim(void)
{
    for (unsigned i = 0; libraries && i < LIB_LIMIT; i++)
        if (libraries[i].file && !libraries[i].users)
            forget(&libraries[i]);
}

void release_mask(uint32_t mask)
{
    for (unsigned i = 0; mask && i < LIB_LIMIT; i++) {
        shared_library_t *lib = &libraries[i];
        if (!(mask & (1u << i)) || --lib->users)
            continue;
        if (!lib->ready || !lib->file->readonly || pmm_free_bytes() < 512 * 1024)
            forget(lib);
        else
            lib->last_idle = ++idle_clock;
    }
    /* Evict whole idle objects, not the entire cache on a single miss. */
    unsigned limit = pmm_free_bytes() < 8 * 1024 * 1024 ? 64u : 256u;
    while (mask && dynlink_pages(false) > limit) {
        shared_library_t *oldest = NULL;
        for (unsigned i = 0; i < LIB_LIMIT; i++) {
            shared_library_t *lib = &libraries[i];
            if (lib->frames && !lib->users &&
                (!oldest || idle_clock - lib->last_idle > idle_clock - oldest->last_idle))
                oldest = lib;
        }
        if (!oldest)
            break;
        forget(oldest);
    }
}

void dynlink_release(dynlink_state_t *state)
{
    release_mask(state->mask);
    state->mask = 0;
}

static fs_node_t *library_child(const fs_node_t *root, const char *dir, const char *leaf)
{
    if (*dir) {
        root = fs_child(root, dir);
        if (!root || root->type != FS_DIR || strcmp(root->name, dir))
            return NULL;
    }
    return fs_child(root, leaf);
}

int library_slot(const char *name, const dynlink_state_t *state)
{
    if (!valid_library_name(name))
        return -1;
    if (!libraries && !(libraries = kcalloc(LIB_LIMIT, sizeof(*libraries))))
        return -1;
    char subdir[FS_NAME_MAX] = "";
    const char *leaf = strchr(name, '/');
    if (leaf) {
        strlcpy(subdir, name, leaf - name + 1);
        leaf++;
    } else
        leaf = name;
    bool reserved = runtime_name(leaf, strchr(leaf, '.') - leaf);
    fs_node_t *file = reserved ? NULL : library_child(state->private_lib, subdir, leaf);
    if ((state->required_origin == 1 && file) || (state->required_origin == 2 && !file))
        return -1;
    /* Explicit system/private opens keep their original provenance. */
    if (!file && !reserved && state->personal && !state->required_origin) {
        fs_node_t *home;
        if (fs_resolve(fs_root(), known_path(CIEL_PATH_HOME), &home) == FS_OK) {
            fs_node_t *dir = fs_child(home, ".lib");
            if (dir && dir->type == FS_DIR)
                file = library_child(dir, subdir, leaf);
        }
    }
    fs_node_t *system;
    if (!file && fs_resolve(fs_root(), "/system/lib", &system) == FS_OK)
        file = library_child(system, subdir, leaf);
    if (!file || file->type != FS_FILE || strcmp(file->name, leaf) ||
        !storage_online(file->vnode.mount)) {
        klog("[ld  ] missing %s\n", name);
        if (state->missing_out)
            strlcpy(state->missing_out, name, FS_NAME_MAX);
        return -1;
    }
    bool full = true;
    for (unsigned i = 0; i < LIB_LIMIT; i++)
        if (fs_same_object(libraries[i].file, file) &&
            libraries[i].revision == file->revision && !strcmp(libraries[i].file->name, leaf))
            return (int)i;
        else if (!libraries[i].file)
            full = false;
    const elf_header_t *header;
    uint32_t span;
    elf_header_t raw;
    if (!fs_read_at(file, 0, &raw, sizeof(raw)) || !raw.phnum || raw.phnum > 16 ||
        raw.phoff < sizeof(raw) || file->pins == 255)
        return -1;
    size_t bytes = raw.phnum * sizeof(program_header_t);
    elf_header_t *image = kmalloc(sizeof(raw) + bytes);
    if (!image)
        return -1;
    *image = raw;
    image->phoff = sizeof(raw);
    if (!fs_read_at(file, raw.phoff, image + 1, bytes) ||
        !valid_image(image, sizeof(raw) + bytes, ELF_DYN, &header) ||
        !shared_segments_valid(image, file->size, header, &span))
        goto fail;
    if (full || pmm_free_bytes() < 1024 * 1024)
        dynlink_reclaim();
    for (unsigned i = 0; i < LIB_LIMIT; i++)
        if (!libraries[i].file) {
            uintptr_t base = LIB_START;
            bool conflict;
            do {
                conflict = false;
                if (span > LIB_END - base) {
                    if (full)
                        goto fail;
                    dynlink_reclaim();
                    full = true;
                    base = LIB_START;
                    conflict = true;
                    continue;
                }
                for (unsigned j = 0; j < LIB_LIMIT; j++)
                    if (libraries[j].file &&
                        base < libraries[j].base + libraries[j].span &&
                        libraries[j].base < base + span) {
                        base = libraries[j].base + libraries[j].span;
                        conflict = true;
                        break;
                    }
            } while (conflict);
            libraries[i].file = file;
            fs_hold(file);
            file->pins++;
            libraries[i].revision = file->revision;
            libraries[i].header = image;
            libraries[i].base = base;
            libraries[i].span = span;
            return (int)i;
        }
fail:
    kfree(image);
    return -1;
}
