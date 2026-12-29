/* x64 UEFI application. No firmware calls or pointers survive handoff. */
#include <ciel/boot_info.h>

typedef uint64_t status_t;
typedef struct { uint32_t a; uint16_t b, c; uint8_t d[8]; } guid_t;
typedef struct { uint32_t type, pad; uint64_t base, virt, pages, flags; } memory_t;
typedef struct {
    uint32_t version;
    void *parent, *system, *device;
} loaded_t;
typedef struct file file_t;
struct file {
    uint64_t revision;
    status_t (*open)(file_t *, file_t **, const uint16_t *, uint64_t, uint64_t);
    status_t (*close)(file_t *);
    void *delete;
    status_t (*read)(file_t *, uint64_t *, void *);
};
typedef struct {
    uint64_t revision;
    status_t (*open_volume)(void *, file_t **);
} filesystem_t;
typedef struct {
    uint32_t version, width, height, format, masks[4], stride;
} mode_info_t;
typedef struct {
    uint32_t count, current;
    mode_info_t *info;
    uint64_t info_size, address, size;
} mode_t;
typedef struct { void *query, *set, *blt; mode_t *mode; } graphics_t;
typedef struct {
    uint64_t header[3];
    void *raise, *restore;
    status_t (*allocate)(unsigned, unsigned, uint64_t, uint64_t *);
    status_t (*free_pages)(uint64_t, uint64_t);
    status_t (*memory_map)(uint64_t *, void *, uint64_t *, uint64_t *, uint32_t *);
    void *before_handle[11];
    status_t (*handle)(void *, const guid_t *, void **);
    void *before_exit[9];
    status_t (*exit_boot)(void *, uint64_t);
    void *before_locate[10];
    status_t (*locate)(const guid_t *, void *, void **);
} services_t;
typedef struct { guid_t id; uint64_t address; } config_t;
typedef struct {
    uint64_t header[3];
    void *vendor;
    uint32_t version;
    void *input, *in, *output, *out, *error, *err, *runtime;
    services_t *boot;
    uint64_t count;
    config_t *tables;
} system_t;
typedef struct {
    uint32_t magic, length, entry, end;
    char command[128];
    uint8_t hash[32], padding[336];
} payload_t;
_Static_assert(sizeof(payload_t) == 512, "payload header");
_Static_assert(offsetof(services_t, exit_boot) == 232, "ExitBootServices");
_Static_assert(offsetof(services_t, locate) == 320, "LocateProtocol");

static const guid_t image_id = {0x5b1b31a1,0x9562,0x11d2,{0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const guid_t fs_id = {0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const guid_t gop_id = {0x9042a9de,0x23dc,0x4a38,{0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};
static const guid_t acpi_id = {0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0,0x80,0xc7,0x3c,0x88,0x81}};
static uint64_t map[8192];
static payload_t payload;
extern NORETURN void enter_kernel(uint64_t entry, boot_info_t *info);

static bool read_all(file_t *f, void *buf, uint64_t size)
{
    uint64_t n = size;
    return !f->read(f, &n, buf) && n == size;
}

static bool display(services_t *bs, boot_info_t *info)
{
    graphics_t *gop;
    if (bs->locate(&gop_id, NULL, (void **)&gop) || !gop->mode || !gop->mode->info)
        return false;
    mode_t *mode = gop->mode;
    mode_info_t *m = mode->info;
    if (m->format > 1 || !mode->address || mode->address > UINT32_MAX ||
        mode->size > 0x100000000ULL - mode->address || !m->height || !m->width ||
        m->stride < m->width || m->stride > UINT32_MAX / 4 ||
        (uint64_t)m->stride * 4 * m->height > mode->size)
        return false;
    info->framebuffer = (boot_framebuffer_t){
        mode->address, m->width, m->height, m->stride * 4, 32,
        m->format ? 16 : 0, 8, m->format ? 0 : 16
    };
    return true;
}

static bool describe(boot_info_t *info, uint64_t bytes, uint64_t stride)
{
    if (stride < sizeof(memory_t) || bytes % stride)
        return false;
    info->memory_count = 0;
    for (uint64_t off = 0; off < bytes; off += stride) {
        memory_t *m = (memory_t *)((uint8_t *)map + off);
        /* Boot services, loader and conventional memory are reclaimable.
         * Keep runtime, ACPI and MMIO ranges out of the frame allocator. */
        if (!((m->type >= 1 && m->type <= 4) || m->type == 7) || !m->pages || m->flags >> 63)
            continue;
        if (info->memory_count) {
            boot_memory_entry_t *last = &info->memory[info->memory_count - 1];
            if (last->base + last->length == m->base) {
                last->length += m->pages * 4096;
                continue;
            }
        }
        if (info->memory_count == BOOT_MEMORY_ENTRIES)
            return false;
        info->memory[info->memory_count++] = (boot_memory_entry_t){
            m->base, m->pages * 4096, BOOT_MEMORY_USABLE, 0
        };
    }
    return info->memory_count != 0;
}

status_t efi_main(void *image, system_t *st)
{
    services_t *bs = st->boot;
    loaded_t *loaded;
    filesystem_t *fs;
    file_t *root = NULL, *file = NULL;
    uint64_t start = 0x100000, ap = 0x10000, sipi = 0x8000;
    uint64_t pages = 0;
    bool kernel_reserved = false, ap_reserved = false, sipi_reserved = false;
    if (bs->handle(image, &image_id, (void **)&loaded) ||
        bs->handle(loaded->device, &fs_id, (void **)&fs) ||
        fs->open_volume(fs, &root) || root->open(root, &file, L"\\CIEL.BIN", 1, 0))
        goto fail;
    if (!read_all(file, &payload, sizeof(payload)) || payload.magic != CIEL_BOOT_MAGIC ||
        payload.entry < start || payload.entry >= start + payload.length ||
        payload.end < start + payload.length || payload.end > 0x600000 ||
        payload.command[127] || (uintptr_t)enter_kernel >= UINT32_MAX - 4096)
        goto fail;
    pages = (payload.end - start + 4095) / 4096;
    /* AllocateAddress, EfiLoaderData: never overwrite firmware-owned RAM. */
    kernel_reserved = !bs->allocate(2, 2, pages, &start);
    ap_reserved = kernel_reserved && !bs->allocate(2, 2, 2, &ap);
    sipi_reserved = ap_reserved && !bs->allocate(2, 2, 1, &sipi);
    if (!sipi_reserved)
        goto fail;
    if (!read_all(file, (void *)start, payload.length) || !read_all(file, (void *)ap, 2048))
        goto fail;
    file->close(file);
    root->close(root);
    file = root = NULL;
    for (uint64_t p = start + payload.length; p < payload.end; p++)
        *(uint8_t *)p = 0;
    boot_info_t *info = (void *)(ap + 4096);
    for (unsigned i = 0; i < sizeof(*info); i++)
        ((uint8_t *)info)[i] = 0;
    info->size = sizeof(*info);
    info->version = CIEL_BOOT_VERSION;
    info->bios_drive = UINT32_MAX;
    for (unsigned i = 0; i < sizeof(payload.command); i++)
        info->command_line[i] = payload.command[i];
    for (unsigned i = 0; i < sizeof(payload.hash); i++)
        info->driver_index_hash[i] = payload.hash[i];
    for (uint64_t i = 0; i < st->count; i++) {
        config_t *t = &st->tables[i];
        unsigned j = 0;
        while (j < sizeof(guid_t) && ((uint8_t *)&t->id)[j] == ((const uint8_t *)&acpi_id)[j])
            j++;
        if (j == sizeof(guid_t) && t->address <= UINT32_MAX)
            info->rsdp_address = t->address;
    }
    if (!display(bs, info))
        goto fail;
    for (unsigned retry = 0; retry < 3; retry++) {
        uint64_t bytes = sizeof(map), key, stride;
        uint32_t version;
        if (bs->memory_map(&bytes, map, &key, &stride, &version) || !describe(info, bytes, stride))
            goto fail;
        if (!bs->exit_boot(image, key))
            enter_kernel(payload.entry, info);
    }
fail:
    if (file)
        file->close(file);
    if (root)
        root->close(root);
    if (sipi_reserved)
        bs->free_pages(sipi, 1);
    if (ap_reserved)
        bs->free_pages(ap, 2);
    if (kernel_reserved)
        bs->free_pages(start, pages);
    return (1ULL << 63) | 1; /* EFI_LOAD_ERROR */
}
