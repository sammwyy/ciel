/* Firmware reads the loader, kernel and AP trampoline from Boot. Everything
 * else, including the user's home, lives on the same root volume. */
#include "internal.h"
#include <ciel/fs/disk.h>
#include <ciel/fs/fat.h>
#include <ciel/fs/partition.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/mm/heap.h>
#include <uapi/ciel/gpt.h>

enum { MIB = 2048, BOOT_START = 64, BOOT = 0xda, ROOT = 0x83, MAX_ROOT = UINT32_MAX / 256 };
typedef struct PACKED {
    uint8_t active, chs[3], type, end[3];
    uint32_t start, sectors;
} part_t;

/* boot/bios/mbr.asm */
typedef struct PACKED {
    uint8_t code[352];
    char id[32], magic[8];
    uint32_t loader;
    char profile[32];
    uint32_t payload_crc, crc, filesystem, signature;
    uint16_t uefi;
    part_t part[4];
    uint16_t end;
} mbr_t;
_Static_assert(sizeof(mbr_t) == 512, "Ciel MBR");

static uint32_t checksum(mbr_t *m)
{
    uint32_t saved = m->crc;
    m->crc = 0;
    uint32_t crc = ~partition_crc(~0u, (uint8_t *)m, sizeof(*m));
    m->crc = saved;
    return crc;
}

static void uuid_text(char out[32], const uint8_t uuid[16])
{
    const char *digits = "0123456789abcdef";
    for (unsigned i = 0; i < 16; i++) {
        out[2*i] = digits[uuid[i] >> 4];
        out[2*i+1] = digits[uuid[i] & 15];
    }
}

typedef struct {
    uint64_t start[2], length[2];
    unsigned count;
} layout_t;

static bool collect_partition(block_device_t *v, void *arg)
{
    layout_t *layout = arg;
    unsigned i = layout->count++;
    if (i == 2)
        return false;
    layout->start[i] = v->start_lba;
    layout->length[i] = v->sector_count;
    return true;
}

static bool fat_root(unsigned fs)
{
    return fs == CIEL_ROOT_FAT16 || fs == CIEL_ROOT_FAT32 || fs == CIEL_ROOT_EXFAT;
}

static unsigned partition_type(unsigned fs)
{
    if (fs == CIEL_ROOT_EXFAT || fs == CIEL_ROOT_NTFS)
        return 0x07;
    return fs == CIEL_ROOT_FAT16 ? 0x0e : fs == CIEL_ROOT_FAT32 ? 0x0c : ROOT;
}

static bool root_matches(const mount_t *v, unsigned fs)
{
    if (fs == CIEL_ROOT_NTFS)
        return v->fs == &ntfs_fs && !v->root->readonly;
    if (fs == CIEL_ROOT_EXFAT)
        return v->fs == &exfat_fs;
    if (fat_root(fs))
        return v->fs == &fat_fs && ((fat_t *)v->data)->width == (fs == CIEL_ROOT_FAT16 ? 2 : 4);
    return fs == CIEL_ROOT_EXT4 ? v->fs == &ext4_fs && v->journaled : v->fs == &ext2_fs;
}

static bool valid_layout(block_device_t *d, mbr_t *m, ciel_image_t *plan)
{
    if (m->end != 0xaa55 || checksum(m) != m->crc ||
        memcmp(m->magic, "CIELHD01", 8) || m->loader != BOOT_START || m->filesystem >= CIEL_ROOT_COUNT)
        return false;
    part_t *p = m->part;
    bool gpt = p[0].type == 0xee;
    if (m->uefi > 1 || (m->uefi && !gpt))
        return false;
    if (!gpt && (p[0].type != BOOT || p[0].active != 128 || p[1].type != partition_type(m->filesystem) ||
                 p[1].active || p[2].type || p[3].type))
        return false;
    layout_t layout = {0};
    if (partition_scan(d, collect_partition, &layout) || layout.count != 2)
        return false;
    uint64_t start = layout.start[1], length = layout.length[1];
    if (layout.start[0] != BOOT_START || start != BOOT_START + layout.length[0] ||
        start > UINT32_MAX || start % MIB || length < 4*MIB || length % MIB ||
        length / MIB > MAX_ROOT)
        return false;
    plan->boot_start = BOOT_START;
    plan->root_start = start;
    plan->root_mib = length / MIB;
    plan->gpt = gpt;
    plan->uefi = m->uefi;
    plan->filesystem = m->filesystem;
    uint8_t sb[120];
    char uuid[32];
    if (plan->filesystem == CIEL_ROOT_NTFS) {
        uint8_t serial[16] = {0};
        if (!block_bytes(d, start * 512, sb, sizeof(sb)) || memcmp(sb + 96, "CIEL-NTFS-2", 11))
            return false;
        memcpy(serial, sb + 72, 8);
        uuid_text(uuid, serial);
    } else {
        bool fat = fat_root(plan->filesystem);
        unsigned offset = plan->filesystem == CIEL_ROOT_EXFAT ? 32 : fat ? 0 : 1024;
        if (!block_bytes(d, start * 512 + offset, sb, sizeof(sb)) ||
            (fat ? memcmp(sb + 96, "CIELFAT1", 8) != 0 : get16(sb + 56) != 0xef53))
            return false;
        uuid_text(uuid, sb + 104);
    }
    return !memcmp(uuid, m->profile, 32);
}

/* Never auto-mount an unselected home, even on another Live CD. */
bool install_detect(block_device_t *disk)
{
    char magic[8];
    if (disk->sector_size != 512 || disk->parent ||
        !block_bytes(disk, 384, magic, sizeof(magic)))
        return false;
    if (!memcmp(magic, "CIELISO1", 8))
        disk->ciel_iso = true;
    else if (!memcmp(magic, "CIELHD01", 8))
        disk->ciel_installed = disk->partitioned = true;
    else if (!memcmp(magic, "CIELAB0", 7))
        disk->partitioned = true; /* reserve incompatible prototype disks */
    else
        return false;
    disk->protected_disk = true;
    return true;
}

/* An installation stays private even when it is not the running system.
 * Only a separate Live system may replace it, never a mounted root. */
bool install_offline(const block_device_t *disk)
{
    if (!disk->ciel_installed || !disk->protected_disk || disk->refs || disk->parent ||
        disk->ciel_iso || disk->removed || disk->media_pending || disk->write_error ||
        disk->sector_size != 512 || disk->read_only || !disk->write || !disk->flush)
        return false;
    fs_node_t *system = fs_child(fs_root(), "system");
    mount_t *src = system ? system->vnode.mount : NULL;
    return src && src->fs == &iso9660_fs && !src->device->parent &&
           src->device != disk && storage_online(src);
}

static block_device_t root_view(block_device_t *d, const ciel_image_t *p)
{
    block_device_t v = {.parent = d, .start_lba = p->root_start,
        .sector_count = (uint64_t)p->root_mib * MIB,
        .sector_size = 512, .read_only = d->read_only,
        .write = d->write, .flush = d->flush};
    ksnprintf(v.name, sizeof(v.name), "%.18sp2", d->name);
    return v;
}

fs_result_t install_mount(const char *id, const char *profile, mount_t **system)
{
    block_device_t root = {0};
    unsigned fs = 0;
    fs_result_t missing = FS_ERR_NOENT;
    for (block_device_t *d = block_device_first(); d; d = d->next_disk) {
        mbr_t m;
        ciel_image_t plan;
        if (!d->ciel_installed)
            continue;
        if (!block_read(d, 0, &m, 1)) {
            missing = FS_ERR_IO;
            continue;
        }
        if (memcmp(m.id, id, 32) || memcmp(m.profile, profile, 32))
            continue;
        if (!valid_layout(d, &m, &plan)) {
            klog("[root] %s: invalid installed header, partition layout or volume ID\n", d->name);
            return FS_ERR_CORRUPT;
        }
        if (root.parent)
            return FS_ERR_EXIST;
        root = root_view(d, &plan);
        fs = plan.filesystem;
    }
    if (!root.parent)
        return missing;
    fs_result_t r = storage_probe(&root, false, system);
    if (r)
        return r;
    fs_node_t *file;
    char marker[32];
    if (!root_matches(*system, fs))
        r = FS_ERR_FORMAT;
    else if ((*system)->needs_recovery ||
             fs_lookup((*system)->root, ".ciel-updating", &file) != FS_ERR_NOENT ||
             fs_resolve((*system)->root, "system/live.id", &file) || file->size != sizeof(marker) ||
             !fs_read_at(file, 0, marker, sizeof(marker)) || memcmp(marker, id, sizeof(marker)))
        r = FS_ERR_CORRUPT;
    if (r) {
        fs_detach((*system)->root);
        *system = NULL;
    }
    return r;
}

/* The private target mount pins its device until commit or owner exit. */
typedef struct image_copy {
    ciel_image_t plan;
    mbr_t mbr;
    uint32_t crc, previous, boot_lba, boot_sectors;
    unsigned phase, depth;
    mount_t *target;
    struct {
        fs_iter_t it;
        fs_node_t *dest;
    } path[16];
    uint8_t buffer[4096], check[4096];
} copy_t;

static void close_target(copy_t *job)
{
    for (unsigned i = 0; i <= job->depth; i++)
        if (job->path[i].dest)
            fs_drop(job->path[i].dest);
    fs_detach(job->target->root);
    job->target = NULL;
}

void disk_finish(disk_operation_t *op)
{
    if (!op->device)
        return;
    copy_t *job = op->image;
    if (job && job->target) {
        storage_sync(job->target);
        close_target(job);
    }
    kfree(job);
    /* A hot-unplugged slot may already refer to a different disk. */
    block_device_t *disk = disk_device(op->device);
    if (disk && disk->operation == op) {
        disk->operation = NULL;
        block_changed();
    }
    *op = (disk_operation_t){0};
}

bool disk_image_format_range(const disk_operation_t *op, const ciel_disk_io_t *io)
{
    const copy_t *job = op->image;
    if (!job || job->plan.device != io->device || job->plan.current[0] ||
        job->phase != CIEL_IMAGE_COPY || job->target)
        return false;
    unsigned start = job->plan.root_start;
    uint64_t length = (uint64_t)job->plan.root_mib * MIB;
    return io->lba >= start && io->sectors <= length && io->lba - start <= length - io->sectors;
}

static fs_result_t plan_copy(copy_t *c, mount_t *source, block_device_t *d, bool update)
{
    ciel_image_t *p = &c->plan;
    mbr_t *m = &c->mbr;
    fs_node_t *id, *boot;
    if (!block_bytes(source->device, 0, m, sizeof(*m)) || m->end != 0xaa55 ||
        memcmp(m->magic, "CIELISO1", 8) || m->crc != checksum(m) ||
        fs_resolve(fs_root(), "/system/live.id", &id) || !fs_read_at(id, 0, p->source, 32) ||
        memcmp(m->id, p->source, 32) || source->serial > UINT32_MAX / 4 ||
        fs_resolve(source->root, "boot/ciel-boot.img", &boot) || boot->type != FS_FILE ||
        boot->vnode.id * 4 != m->loader || boot->size < 6144 || boot->size % 2048 ||
        m->loader < 64 || m->loader + boot->size / 512 > source->serial * 4)
        return FS_ERR_CORRUPT;
    mbr_t old;
    if (update && (!block_read(d, 0, &old, 1) || !valid_layout(d, &old, p)))
        return FS_ERR_CORRUPT;
    if (p->uefi > 1 || (p->uefi && !p->gpt))
        return FS_ERR_INVAL;
    if (p->uefi) {
        /* ESP and kernel are both inside the checksummed Live image.
         * Only CIEL.BIN's command line changes on an installed disk. */
        if (fs_resolve(source->root, "boot/ciel-efi.img", &boot) ||
            boot->type != FS_FILE || boot->size < 17 * 512 || boot->size % 2048 ||
            boot->vnode.id < 16 || boot->vnode.id + boot->size / 2048 > source->serial ||
            !fs_read_at(boot, 16 * 512, c->buffer, 512) ||
            memcmp(c->buffer, "LEIC", 4) || memcmp(c->buffer + 16, "root=live:", 10) ||
            memcmp(c->buffer + 26, m->id, 32))
            return FS_ERR_CORRUPT;
    }
    c->boot_lba = boot->vnode.id * 4;
    c->boot_sectors = boot->size / 512;
    p->blocks = source->serial;
    p->device = d->registration;
    p->boot_start = BOOT_START;
    if (update) {
        c->previous = old.crc;
        memcpy(p->current, old.id, 32);
        memcpy(m->profile, old.profile, 32);
        m->signature = old.signature;
        memcpy(m->part, old.part, sizeof(m->part));
        if (c->boot_sectors > p->root_start - BOOT_START)
            return FS_ERR_NOSPACE;
    } else {
        if (p->gpt > 1 || p->filesystem >= CIEL_ROOT_COUNT ||
            (!p->gpt && d->sector_count > UINT32_MAX))
            return FS_ERR_INVAL;
        uint64_t capacity = (d->sector_count - (p->gpt ? 33 : 0)) / MIB;
        /* Align the root to the next MiB after the actual boot payload. */
        unsigned reserved = (BOOT_START + c->boot_sectors + MIB - 1) / MIB;
        p->root_start = reserved * MIB;
        if (capacity < reserved + (source->serial + 511ULL) / 512 + 2)
            return FS_ERR_NOSPACE;
        if (capacity - reserved > MAX_ROOT)
            return FS_ERR_UNSUPPORTED;
        p->root_mib = capacity - reserved;
        if ((p->filesystem == CIEL_ROOT_EXT4 && p->root_mib < 16) ||
            (p->filesystem == CIEL_ROOT_NTFS && (p->root_mib < 64 || p->root_mib > (1u << 23))) ||
            (p->filesystem == CIEL_ROOT_FAT16 && p->root_mib > 2047) ||
            (p->filesystem == CIEL_ROOT_FAT32 && (p->root_mib < 33 || p->root_mib > UINT32_MAX / MIB)))
            return FS_ERR_INVAL;
        memset(m->part, 0, sizeof(m->part));
        if (p->gpt)
            m->part[0] = (part_t){.chs = {0, 2, 0}, .type = 0xee, .end = {255, 255, 255},
                                 .start = 1, .sectors = MIN(d->sector_count - 1, UINT32_MAX)};
        else {
            m->part[0] = (part_t){.active = 128, .type = BOOT, .start = BOOT_START,
                                  .sectors = p->root_start - BOOT_START};
            m->part[1] = (part_t){.type = partition_type(p->filesystem),
                                  .start = p->root_start, .sectors = p->root_mib * MIB};
        }
    }
    memcpy(m->magic, "CIELHD01", 8);
    m->filesystem = p->filesystem;
    m->uefi = p->uefi;
    if (p->uefi) {
        /* Do not jump into a FAT boot sector if started in legacy mode. */
        memset(m->code, 0, sizeof(m->code));
        m->code[0] = 0xcd;
        m->code[1] = 0x18;
    }
    m->loader = BOOT_START;
    c->phase = CIEL_IMAGE_VERIFY;
    c->crc = ~0u;
    return FS_OK;
}

static fs_result_t verify_step(copy_t *c, block_device_t *src, block_device_t *d)
{
    ciel_image_t *p = &c->plan;
    unsigned ratio = 2048 / src->sector_size;
    for (unsigned i = 0; i < 16 && p->done < p->blocks; i++) {
        unsigned n = p->blocks - p->done > 1 ? 2 : 1;
        if (!block_read(src, p->done * ratio, c->buffer, n * ratio))
            return FS_ERR_IO;
        unsigned skip = p->done ? 0 : 512;
        c->crc = partition_crc(c->crc, c->buffer + skip, n*2048 - skip);
        p->done += n;
    }
    if (p->done == p->blocks) {
        if (~c->crc != c->mbr.payload_crc)
            return FS_ERR_CORRUPT;
        if (!p->current[0]) {
            if (!install_offline(d)) {
                fs_result_t r = storage_unmount_disk(d);
                if (r)
                    return r;
            }
            memset(c->buffer, 0, 1024);
            if (!block_write(d, 0, c->buffer, 2) ||
                !block_write(d, d->sector_count - 1, c->buffer, 1) || !block_flush(d))
                return FS_ERR_IO;
            d->partitioned = d->ciel_installed = d->protected_disk = false;
            block_changed();
        }
        c->phase = CIEL_IMAGE_COPY;
    }
    return FS_OK;
}

/* Only a fresh installation writes the GPT. */
static fs_result_t write_gpt(block_device_t *d, copy_t *c, const uint8_t uuid[16])
{
    uint64_t last = d->sector_count - 1;
    gpt_header_t header = {.version = 0x10000, .size = 92,
                           .first = 34, .last = last - 33, .count = 128, .stride = 128};
    memcpy(header.magic, "EFI PART", 8);
    memcpy(header.guid, uuid, 16);
    static const uint8_t bios_boot[16] = {
        0x48, 0x61, 0x68, 0x21, 0x49, 0x64, 0x6f, 0x6e, 0x74, 0x4e, 0x65, 0x65, 0x64, 0x45, 0x46, 0x49
    };
    static const uint8_t esp[16] = {
        0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11, 0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b
    };
    const uint8_t *boot_type = c->plan.uefi ? esp : bios_boot;
    const uint8_t *root_type = partition_type(c->plan.filesystem) != ROOT ? basic_data : linux_data;
    const char *names[] = {"Boot", "Ciel"};
    gpt_entry_t entries[4] = {0};
    for (unsigned i = 0; i < 2; i++) {
        gpt_entry_t *e = &entries[i];
        memcpy(e->type, i ? root_type : boot_type, 16);
        memcpy(e->guid, uuid, 16);
        e->guid[15] ^= i + 1;
        e->first = i ? c->plan.root_start : BOOT_START;
        e->last = c->plan.root_start + (i ? (uint64_t)c->plan.root_mib * MIB : 0) - 1;
        for (unsigned j = 0; names[i][j]; j++)
            e->label[j] = names[i][j];
    }
    for (int backup = 1; backup >= 0; backup--) {
        header.self = backup ? last : 1;
        header.backup = backup ? 1 : last;
        header.table = backup ? last - 32 : 2;
        uint32_t crc = ~0u;
        memset(c->buffer, 0, sizeof(c->buffer));
        memcpy(c->buffer, entries, sizeof(entries));
        for (unsigned i = 0; i < 32; i += 8) {
            crc = partition_crc(crc, c->buffer, sizeof(c->buffer));
            if (!block_write(d, header.table + i, c->buffer, 8))
                return FS_ERR_IO;
            memset(c->buffer, 0, sizeof(entries));
        }
        header.table_crc = ~crc;
        header.crc = 0;
        header.crc = ~partition_crc(~0u, (uint8_t *)&header, header.size);
        if (!block_write(d, header.self, &header, 1) || !block_flush(d))
            return FS_ERR_IO;
    }
    return FS_OK;
}

static fs_result_t open_root(block_device_t *d, copy_t *c, bool update)
{
    if (update) {
        mbr_t old;
        ciel_image_t plan;
        if (!block_read(d, 0, &old, 1) || !valid_layout(d, &old, &plan) || old.crc != c->previous ||
            plan.root_start != c->plan.root_start || plan.root_mib != c->plan.root_mib)
            return FS_ERR_CORRUPT;
    }
    block_device_t data = root_view(d, &c->plan);
    mount_t *v;
    fs_result_t r = storage_probe(&data, true, &v);
    if (r)
        return r;
    /* Other processes must never see the offline account database or
     * have access to this writable mount during the copy. */
    vfs_node_unlink(v->root);
    c->target = v;
    c->path[0].dest = v->root;
    fs_hold(v->root);
    c->plan.done = 0;
    if (!root_matches(v, c->plan.filesystem))
        return FS_ERR_FORMAT;
    const char *empty = v->journaled ? "CIEL-JOUR-0\n" : "CIEL-DATA-0\n";
    const char *ready = v->journaled ? "CIEL-JOUR-2\n" : "CIEL-DATA-2\n";
    if (update) {
        fs_node_t *marker = fs_child(v->root, ".ciel-data"), *pending;
        char magic[12];
        if (!marker || marker->size != sizeof(magic) || !fs_read_at(marker, 0, magic, sizeof(magic)) ||
            memcmp(magic, v->private_profile ? ready : empty, sizeof(magic)))
            return FS_ERR_CORRUPT;
        r = fs_lookup(v->root, ".ciel-updating", &pending);
        if (!r)
            return pending->type == FS_FILE && !pending->vnode.multiple_links ? FS_OK : FS_ERR_CORRUPT;
        if (r != FS_ERR_NOENT)
            return r;
        /* An interrupted in-place update must be retried from Live,
         * not started with a mixture of kernel and userland versions. */
        r = fs_create(v->root, ".ciel-updating", NULL);
        return r ? r : storage_sync(v);
    }
    fs_iter_t it = {0};
    if (v->private_profile || fs_next(v->root, &it) || it.error != FS_ERR_NOENT)
        return FS_ERR_FORMAT;
    const char *dirs[] = {"config", "data", "users", "shared"};
    for (unsigned i = 0; !r && i < ARRAY_SIZE(dirs); i++)
        r = fs_mkdir(v->root, dirs[i], NULL);
    if (!r)
        r = fs_write_path(v->root, ".ciel-data", empty, 12, false);
    uuid_text(c->mbr.profile, v->uuid);
    c->mbr.signature = v->serial;
    return r;
}

static bool managed(const char *name)
{
    return !strcmp(name, "system") || !strcmp(name, "apps") || !strcmp(name, "tests");
}

/* Compare before writing: unchanged files cost no space and no writes.
 * Never resolve a target path through a link into a user's directory. */
static fs_result_t copy_file(copy_t *c, fs_node_t *src, fs_node_t *dst)
{
    for (uint64_t off = 0; off < src->size; off += sizeof(c->buffer)) {
        unsigned n = MIN(src->size - off, sizeof(c->buffer));
        if (!fs_read_at(src, off, c->buffer, n))
            return FS_ERR_IO;
        if (off + n <= dst->size) {
            if (!fs_read_at(dst, off, c->check, n))
                return FS_ERR_IO;
            if (!memcmp(c->check, c->buffer, n))
                continue;
        }
        fs_result_t r = fs_write_at(dst, off, c->buffer, n);
        if (r)
            return r;
        if (!fs_read_at(dst, off, c->check, n) || memcmp(c->check, c->buffer, n))
            return FS_ERR_IO;
    }
    if (dst->size > src->size)
        return fs_truncate(dst, src->size);
    return FS_OK;
}

/* Only the three sealed trees are factory-owned. Remove obsolete
 * components there, never in the other directories of the shared root. */
static fs_result_t remove_obsolete(fs_node_t *src, fs_node_t *dst, bool root)
{
    fs_iter_t it = {0};
    for (fs_node_t *entry; (entry = fs_next(dst, &it)); ) {
        if (root && !managed(entry->name))
            continue;
        fs_iter_t files = {0};
        fs_node_t *file;
        while ((file = fs_next(src, &files)) && strcmp(file->name, entry->name))
            ;
        if (file)
            continue;
        if (files.error != FS_ERR_NOENT)
            return files.error;
        fs_node_t *old;
        fs_result_t r = fs_lookup(dst, entry->name, &old);
        if (r || (r = fs_remove_node(old, true)))
            return r;
        it = (fs_iter_t){0};
    }
    return it.error == FS_ERR_NOENT ? FS_OK : it.error;
}

/* Each directory owns an iterator. Its ISO entry stays valid until we
 * finish that subtree and resume the parent. Yield to the UI per file. */
static fs_result_t copy_step(copy_t *c, mount_t *source, block_device_t *d, bool update)
{
    if (!c->target) {
        fs_result_t r = open_root(d, c, update);
        if (r)
            return r;
    }
    for (;;) {
        unsigned depth = c->depth;
        fs_node_t *src = depth ? &c->path[depth-1].it.entry : source->root;
        fs_node_t *dst = c->path[depth].dest;
        fs_iter_t *it = &c->path[depth].it;
        fs_node_t *file = fs_next(src, it);
        if (!file) {
            if (it->error != FS_ERR_NOENT)
                return it->error;
            if (update) {
                fs_result_t r = remove_obsolete(src, dst, !depth);
                if (r)
                    return r;
            }
            if (!depth) {
                c->phase = CIEL_IMAGE_COMMIT;
                c->plan.done = c->plan.blocks;
                return FS_OK;
            }
            fs_drop(dst);
            c->depth--;
            continue;
        }
        if (!depth && !managed(file->name))
            continue;
        if ((!depth && file->type != FS_DIR) || vfs_validate_name(file->name))
            return FS_ERR_CORRUPT;
        fs_node_t *child;
        fs_result_t r = fs_lookup(dst, file->name, &child);
        if (r == FS_ERR_NOENT)
            r = vfs_create_at(dst, file->name, file->type, &child);
        if (r)
            return r;
        if (child->type != file->type || child->vnode.multiple_links)
            return FS_ERR_CORRUPT;
        if (file->type == FS_FILE) {
            r = copy_file(c, file, child);
            if (!r)
                c->plan.done = MIN(c->plan.blocks - 1, c->plan.done + (file->size + 2047) / 2048);
            return r;
        }
        if (depth + 1 == ARRAY_SIZE(c->path))
            return FS_ERR_LOOP;
        fs_hold(child);
        c->depth++;
        c->path[c->depth].dest = child;
        c->path[c->depth].it = (fs_iter_t){0};
    }
}

static fs_result_t commit(copy_t *c, block_device_t *src, block_device_t *d, bool update)
{
    mount_t *v = c->target;
    fs_result_t r = storage_sync(v);
    if (r)
        return r;
    if (!update && c->plan.gpt && (r = write_gpt(d, c, v->uuid)))
        return r;
    for (unsigned i = 0; i < c->boot_sectors; i += 8) {
        unsigned n = MIN(8u, c->boot_sectors - i);
        if (!block_bytes(src, (uint64_t)(c->boot_lba + i) * 512, c->buffer, n*512))
            return FS_ERR_IO;
        if (c->plan.uefi && i == 16) {
            char *cmd = (char *)c->buffer + 16;
            memset(cmd, 0, 128);
            memcpy(cmd, "root=disk:", 10);
            memcpy(cmd + 10, c->mbr.id, 32);
            memcpy(cmd + 42, " ciel.data=", 11);
            memcpy(cmd + 53, c->mbr.profile, 32);
        }
        if (!block_write(d, BOOT_START + i, c->buffer, n) ||
            !block_read(d, BOOT_START + i, c->check, n) ||
            memcmp(c->check, c->buffer, n*512))
            return FS_ERR_IO;
    }
    c->mbr.crc = checksum(&c->mbr);
    if (!block_flush(d) || !block_write(d, 0, &c->mbr, 1) || !block_flush(d) ||
        !block_read(d, 0, c->check, 1) || memcmp(c->check, &c->mbr, 512))
        return FS_ERR_IO;
    d->protected_disk = d->partitioned = d->ciel_installed = true;
    if (update) {
        r = fs_remove(v->root, ".ciel-updating", false);
        if (r || (r = storage_sync(v)))
            return r;
    }
    block_changed();
    /* Do not report a bootable disk based on the formatter's in-memory
     * mount. Reopen from sector zero using the same checks as boot. */
    close_target(c);
    r = install_mount(c->mbr.id, c->mbr.profile, &v);
    if (r)
        return r;
    vfs_node_unlink(v->root);
    fs_node_t *dirs[3];
    r = vfs_check_system(v, dirs, false);
    if (!r && v->device->parent != d)
        r = FS_ERR_CORRUPT;
    const char *name = v->fs->name;
    fs_detach(v->root);
    if (r)
        return r;
    klog("[disk] %s complete on %s (Boot + %s)\n", update ? "update" : "install", d->name, name);
    return FS_OK;
}

static fs_result_t image_step(disk_operation_t *op, ciel_image_t *image, bool update)
{
    fs_node_t *system = fs_child(fs_root(), "system");
    mount_t *src = system ? system->vnode.mount : NULL;
    if (!src || src->fs != &iso9660_fs || src->device->parent || !storage_online(src))
        return FS_ERR_UNSUPPORTED;
    block_device_t *d = disk_device(image->device);
    if (!d || d->removed)
        return FS_ERR_REMOVED;
    if (d->operation && d->operation != op)
        return FS_ERR_BUSY;
    if (d == src->device || d->sector_size != 512 || d->read_only || d->write_error ||
        !d->write || !d->flush || d->ciel_iso ||
        (update ? !d->protected_disk || !d->ciel_installed :
         (d->protected_disk || d->ciel_installed) && !install_offline(d)))
        return FS_ERR_ACCESS;
    copy_t *job = op->image;
    bool active = job && job->plan.device == image->device && job->target;
    bool preparing = !update && (image->action == CIEL_IMAGE_PLAN ||
                                 image->action == CIEL_IMAGE_BEGIN || image->action == CIEL_IMAGE_VERIFY);
    if ((!preparing && d->refs != (unsigned)active) || d->busy || d->media_pending)
        return FS_ERR_BUSY;
    fs_result_t r;
    if (image->action == CIEL_IMAGE_PLAN || image->action == CIEL_IMAGE_BEGIN) {
        job = kcalloc(1, sizeof(*job));
        if (!job)
            return FS_ERR_NOMEM;
        job->plan.gpt = image->gpt;
        job->plan.filesystem = image->filesystem;
        job->plan.uefi = image->uefi;
        r = plan_copy(job, src, d, update);
        if (!r && image->action == CIEL_IMAGE_BEGIN) {
            job->plan.action = CIEL_IMAGE_BEGIN;
            if (memcmp(&job->plan, image, sizeof(*image)))
                r = FS_ERR_REMOVED;
            else if (!(r = disk_lock(op, d)))
                op->image = job;
        }
        *image = job->plan;
        if (!op->image)
            kfree(job);
        return r;
    } else if (!job || d->operation != op || job->plan.device != image->device || job->phase != image->action)
        return FS_ERR_INVAL;
    else if (image->action == CIEL_IMAGE_VERIFY)
        r = verify_step(job, src->device, d);
    else if (image->action == CIEL_IMAGE_COPY)
        r = copy_step(job, src, d, update);
    else if (image->action == CIEL_IMAGE_COMMIT)
        r = commit(job, src->device, d, update);
    else
        r = FS_ERR_INVAL;
    *image = job->plan;
    return r;
}

fs_result_t disk_image(disk_operation_t *op, ciel_image_t *image, bool update)
{
    unsigned action = image->action;
    if (op->device && (action == CIEL_IMAGE_PLAN || action == CIEL_IMAGE_BEGIN))
        return FS_ERR_BUSY;
    fs_result_t r = image_step(op, image, update);
    if (r || action == CIEL_IMAGE_COMMIT)
        disk_finish(op);
    return r;
}
