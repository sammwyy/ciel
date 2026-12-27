#include "diskman.h"

/* Only edit our own simple primary tables. Never infer free space from a
 * failed probe, an empty-looking boot sector or a foreign partition table. */
#define MIB_SECTORS 2048u
#define TABLE 446
#define MARKER "CIEL-MBR-1"
#define GPT_MARKER "CIEL-GPT-1"
#define GPT_ENTRIES 128
static uint8_t buf[4096];

static uint16_t get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }
static void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

static bool transfer(const ciel_disk_info_t *d, unsigned lba, void *buf, unsigned n, bool write)
{
    ciel_disk_io_t io = {.device = d->device, .lba = lba, .sectors = n, .buffer = buf};
    return !ciel_ioctl(0, write ? CIEL_IOCTL_DISK_WRITE : CIEL_IOCTL_DISK_READ, (uintptr_t)&io);
}

static uint32_t serial(void)
{
    uint64_t time = 0;
    ciel_load_info_t ticks = {0};
    ciel_wall_time(&time);
    ciel_loadinfo(&ticks);
    return (time * 2654435761u ^ ticks.uptime_ms ^ ciel_getpid()) | 1;
}

static bool zeroes(const uint8_t *p, size_t n)
{
    while (n--)
        if (*p++)
            return false;
    return true;
}

static uint32_t checksum(const uint8_t *mbr)
{
    uint32_t sum = 2166136261u ^ get32(mbr + 20);
    for (unsigned i = 440; i < 512; i++)
        sum = (sum ^ mbr[i]) * 16777619u;
    return sum;
}

typedef struct {
    uint8_t type[16], guid[16];
    uint64_t first, last, flags;
    uint16_t label[36];
} gpt_entry_t;

typedef struct {
    char magic[8];
    uint32_t version, size, crc, reserved;
    uint64_t self, backup, first, last;
    uint8_t guid[16];
    uint64_t table;
    uint32_t count, stride, table_crc;
    uint8_t padding[420];
} gpt_header_t;

_Static_assert(sizeof(gpt_header_t) == 512 && sizeof(gpt_entry_t) == 128, "GPT on-disk layout");
static gpt_entry_t *entries;
static gpt_header_t header;
static const uint8_t basic_data[16] = {
    0xa2, 0xa0, 0xd0, 0xeb, 0xe5, 0xb9, 0x33, 0x44, 0x87, 0xc0, 0x68, 0xb6, 0xb7, 0x26, 0x99, 0xc7
};
static const uint8_t linux_data[16] = {
    0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47, 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4
};

static uint32_t crc32(const void *data, unsigned length)
{
    const uint8_t *p = data;
    uint32_t sum = ~0u;
    while (length--) {
        sum ^= *p++;
        for (unsigned i = 0; i < 8; i++)
            sum = (sum >> 1) ^ (0xedb88320u & -(sum & 1));
    }
    return ~sum;
}

static void guid(uint8_t *out, uint32_t salt)
{
    uint8_t bytes[32];
    if (!ciel_device_entropy(bytes))
        memcpy(out, bytes, 16);
    else {
        unsigned seed = serial() ^ salt;
        for (unsigned i = 0; i < 16; i++) {
            seed = seed * 1664525u + 1013904223u;
            out[i] = seed >> 24;
        }
    }
    out[7] = (out[7] & 15) | 0x40;
    out[8] = (out[8] & 63) | 0x80;
}

static void position_header(unsigned last, bool backup)
{
    header.self = backup ? last : 1;
    header.backup = backup ? 1 : last;
    header.table = backup ? last - 32 : 2;
    header.crc = 0;
    header.crc = crc32(&header, 92);
}

/* Edit only our exact layout with two intact, agreeing copies. A foreign
 * table or recovery via one header is still readable through the kernel. */
static bool read_gpt(const ciel_disk_info_t *disk, uint8_t *mbr)
{
    unsigned last = disk->disk_sectors - 1;
    if (mbr[TABLE + 4] != 0xee || get32(mbr + TABLE + 8) != 1 ||
        get32(mbr + TABLE + 12) != last || !zeroes(mbr + TABLE + 16, 48) ||
        !transfer(disk, 1, &header, 1, false) || memcmp(header.magic, "EFI PART", 8) ||
        header.version != 0x10000 || header.size != 92 || header.reserved ||
        header.first != 34 || header.last != last - 33 || header.count != GPT_ENTRIES ||
        header.stride != 128 || header.table_crc != get32(mbr + 20) || zeroes(header.guid, 16))
        return false;
    gpt_header_t original = header;
    position_header(last, false);
    if (memcmp(&header, &original, 512))
        return false;
    position_header(last, true);
    if (!transfer(disk, last, buf, 1, false) || memcmp(&header, buf, 512))
        return false;
    entries = ciel_resize_arena(16384);
    if (!entries)
        return false;
    for (unsigned i = 0; i < 32; i += 8) {
        void *page = entries + i * 4;
        if (!transfer(disk, 2 + i, page, 8, false) ||
            !transfer(disk, last - 32 + i, buf, 8, false) || memcmp(page, buf, 4096))
            return false;
    }
    return crc32(entries, 16384) == header.table_crc;
}

static bool write_gpt(const ciel_disk_info_t *disk, uint8_t *mbr)
{
    unsigned last = disk->disk_sectors - 1;
    header.table_crc = crc32(entries, 16384);
    put32(mbr + 20, header.table_crc);
    /* A valid primary remains available until the backup is durable. */
    for (int backup = 1; backup >= 0; backup--) {
        position_header(last, backup);
        for (unsigned i = 0; i < 32; i += 8)
            if (!transfer(disk, header.table + i, entries + i * 4, 8, true))
                return false;
        if (!transfer(disk, header.self, &header, 1, true))
            return false;
    }
    return true;
}

typedef struct {
    unsigned slot, start, length, count;
    bool blank, gpt;
} layout_t;

static bool inspect(const ciel_disk_info_t *disk, uint8_t *mbr, layout_t *plan, unsigned gap)
{
    if ((disk->flags & CIEL_DISK_PROTECTED) || disk->sector_size != 512 ||
        disk->disk_sectors < 5 * MIB_SECTORS || disk->disk_sectors > UINT32_MAX ||
        !transfer(disk, 0, mbr, 1, false))
        return false;
    plan->blank = zeroes(mbr, 512);
    plan->gpt = !memcmp(mbr, GPT_MARKER, sizeof(GPT_MARKER));
    if (!plan->blank && ((!plan->gpt && memcmp(mbr, MARKER, sizeof(MARKER))) ||
        get16(mbr + 510) != 0xaa55 || get32(mbr + 16) != checksum(mbr)))
        return false;
    if (plan->gpt && !read_gpt(disk, mbr))
        return false;
    unsigned end = (disk->disk_sectors - (plan->gpt ? 33 : 0)) / MIB_SECTORS;
    unsigned slots = plan->gpt ? GPT_ENTRIES : 4;
    struct extent { unsigned start, end; } used[GPT_ENTRIES];
    for (unsigned i = 0; i < slots; i++) {
        uint8_t *entry = plan->gpt ? (uint8_t *)&entries[i] : mbr + TABLE + 16 * i;
        if (zeroes(entry, plan->gpt ? 128 : 16)) {
            if (plan->count == i)
                plan->slot = i;
            continue;
        }
        uint32_t at, n;
        if (plan->gpt) {
            gpt_entry_t *e = &entries[i];
            if ((memcmp(e->type, basic_data, 16) && memcmp(e->type, linux_data, 16)) ||
                e->first > e->last || e->last > header.last || e->flags || zeroes(e->guid, 16))
                return false;
            for (unsigned j = 0; j < i; j++)
                if (!memcmp(entries[j].guid, e->guid, 16))
                    return false;
            at = e->first;
            n = e->last - e->first + 1;
        } else {
            if (entry[0] || (entry[4] != 4 && entry[4] != 6 && entry[4] != 7 &&
                             entry[4] != 0x0c && entry[4] != 0x83))
                return false;
            at = get32(entry + 8);
            n = get32(entry + 12);
        }
        if (at % MIB_SECTORS ||
            n % MIB_SECTORS || n < 4 * MIB_SECTORS || at >= disk->disk_sectors ||
            n > disk->disk_sectors - at)
            return false;
        unsigned j = plan->count++;
        while (j && used[j - 1].start > at / MIB_SECTORS) {
            used[j] = used[j - 1];
            j--;
        }
        used[j] = (struct extent){at / MIB_SECTORS, (at + n) / MIB_SECTORS};
    }
    unsigned cursor = 1;
    for (unsigned i = 0; i <= plan->count; i++) {
        unsigned next = i == plan->count ? end : used[i].start;
        if (next < cursor)
            return false;
        unsigned run = next - cursor;
        if (plan->count < slots && run >= 4 && run > plan->length && (!gap || cursor == gap)) {
            plan->length = run;
            plan->start = cursor;
        }
        if (i < plan->count)
            cursor = used[i].end;
    }
    return true;
}

int disk_list(unsigned index, disk_t *disk, bool authorized)
{
    *disk = (disk_t){.info.index = index};
    int r = ciel_ioctl(0, CIEL_IOCTL_DISK_LIST, (uintptr_t)&disk->info);
    uint8_t mbr[512];
    layout_t plan = {0};
    if (r == 1 && authorized && inspect(&disk->info, mbr, &plan, 0)) {
        disk->signature = checksum(mbr);
        disk->blank = plan.blank && (disk->info.flags & CIEL_DISK_IDLE);
        disk->managed = !plan.blank;
        disk->gpt = plan.gpt;
        if (!disk->info.start && (disk->info.flags & CIEL_DISK_IDLE))
            disk->free_mib = plan.length;
    }
    return r;
}

static int check_range(const ciel_disk_info_t *disk, unsigned start, unsigned length,
                       bool empty, disk_progress_t progress)
{
    for (unsigned at = 0; at < length;) {
        if (progress && !(at % (4 * MIB_SECTORS)) &&
            !progress(at / MIB_SECTORS, length / MIB_SECTORS))
            return DISK_CANCELLED;
        unsigned n = length - at;
        if (n > 8)
            n = 8;
        if (!transfer(disk, start + at, buf, n, false))
            return CIEL_ERR_IO;
        if (empty && !zeroes(buf, n * 512))
            return CIEL_ERR_NOT_EMPTY;
        at += n;
    }
    return 0;
}

static bool format_fat(const ciel_disk_info_t *disk, uint32_t at, unsigned sectors,
                       uint32_t serial, const char *name, bool fat32)
{
    unsigned per = 1;
    if (fat32) {
        while (per < 8 && sectors / per > 131072)
            per *= 2;
        while (per < 64 && sectors / per > 2097152)
            per *= 2;
    } else {
        while (sectors / per > 65524)
            per *= 2;
    }
    unsigned entries = fat32 ? 128 : 256, reserved = fat32 ? 32 : 1;
    unsigned fat = (sectors / per + entries + 1) / entries;
    unsigned root = reserved + 2 * fat, end = root + (fat32 ? per : 32);
    unsigned clusters = (sectors - (fat32 ? root : end)) / per;
    if (clusters < 4085 || (clusters >= 65525) != fat32 || clusters >= 0xffffff0)
        return false;
    uint8_t boot[512] = {0xeb, 0x3c, 0x90};
    memcpy(boot + 3, "CIEL    ", 8);
    put16(boot + 11, 512);
    boot[13] = per;
    put16(boot + 14, reserved);
    boot[16] = 2;
    if (fat32) {
        boot[1] = 0x58;
        put32(boot + 36, fat);
        put32(boot + 44, 2);
        put16(boot + 48, 1);
        put16(boot + 50, 6);
    } else {
        put16(boot + 17, 512);
        put16(boot + 22, fat);
    }
    if (sectors < 65536)
        put16(boot + 19, sectors);
    else
        put32(boot + 32, sectors);
    boot[21] = 0xf8;
    put16(boot + 24, 63);
    put16(boot + 26, 255);
    put32(boot + 28, at);
    uint8_t *ext = boot + (fat32 ? 64 : 36);
    ext[0] = 0x80;
    ext[2] = 0x29;
    put32(ext + 3, serial);
    memset(ext + 7, ' ', 11);
    memcpy(ext + 7, name, strlen(name));
    memcpy(ext + 18, fat32 ? "FAT32   " : "FAT16   ", 8);
    put16(boot + 510, 0xaa55);
    /* Fill both tables, root and FAT32 backups in one pass. Publish the
     * primary boot sector only after all metadata writes have completed. */
    for (unsigned i = 1; i < end;) {
        unsigned n = end - i > 8 ? 8 : end - i;
        memset(buf, 0, sizeof(buf));
        for (unsigned j = 0; j < n; j++) {
            unsigned sector = i + j;
            uint8_t *p = buf + j * 512;
            if (sector == reserved || sector == reserved + fat) {
                put32(p, fat32 ? 0x0ffffff8 : 0xfffffff8);
                if (fat32) {
                    put32(p + 4, 0xffffffff);
                    put32(p + 8, 0x0fffffff);
                }
            } else if (sector == root) {
                memcpy(p, ext + 7, 11);
                p[11] = 8;
            } else if (fat32 && (sector == 1 || sector == 7)) {
                put32(p, 0x41615252);
                put32(p + 484, 0x61417272);
                put32(p + 488, clusters - 1);
                put32(p + 492, 3);
                put32(p + 508, 0xaa550000);
            } else if (fat32 && sector == 6)
                memcpy(p, boot, sizeof(boot));
        }
        if (!transfer(disk, at + i, buf, n, true))
            return false;
        i += n;
    }
    return transfer(disk, at, boot, 1, true);
}

static int mount_new(const ciel_disk_info_t *disk, unsigned at, unsigned sectors)
{
    /* Re-enumerate after publishing the table. Row numbers can change. */
    for (unsigned i = 0; ; i++) {
        ciel_disk_request_t req = {.target.index = i, .action = CIEL_DISK_MOUNT};
        if (ciel_ioctl(0, CIEL_IOCTL_DISK_LIST, (uintptr_t)&req.target) != 1)
            return MOUNT_FAILED;
        if (req.target.device == disk->device && req.target.start == at && req.target.sectors == sectors)
            return ciel_ioctl(0, CIEL_IOCTL_DISK_APPLY, (uintptr_t)&req) ? MOUNT_FAILED : 0;
    }
}

int disk_operate(const disk_t *target, unsigned action, const char *name, format_t format,
                 disk_progress_t progress)
{
    const ciel_disk_info_t *disk = &target->info;
    if (action != CREATE && action != DELETE_VOLUME) {
        ciel_disk_request_t req = {.target = *disk, .action = action};
        if (name && ciel_strlcpy(req.name, name, sizeof(req.name)) >= sizeof(req.name))
            return CIEL_ERR_NAME_TOO_LONG;
        return ciel_ioctl(0, CIEL_IOCTL_DISK_APPLY, (uintptr_t)&req);
    }
    uint8_t mbr[512];
    layout_t plan = {0};
    if (!(disk->flags & CIEL_DISK_IDLE) || !inspect(disk, mbr, &plan, target->gap_start) ||
        checksum(mbr) != target->signature)
        return CIEL_ERR_BUSY;
    if (action == CREATE) {
        unsigned size = format.mib;
        if (format.gpt && !plan.gpt) {
            if (!plan.blank)
                return CIEL_ERR_INVALID;
            plan.gpt = true;
            plan.length = (disk->disk_sectors - 33) / MIB_SECTORS - 1;
            entries = ciel_resize_arena(16384);
            if (!entries)
                return CIEL_ERR_NO_MEMORY;
            memset(entries, 0, 16384);
            header = (gpt_header_t){.version = 0x10000, .size = 92,
                .first = 34, .last = disk->disk_sectors - 34, .count = GPT_ENTRIES, .stride = 128};
            memcpy(header.magic, "EFI PART", 8);
            guid(header.guid, disk->device);
        }
        if (disk->start || size < 4 || size > plan.length || format.type >= FORMAT_COUNT ||
            (format.type == FORMAT_FAT32 && size < MIN_FAT32_MIB) ||
            (format.type == FORMAT_FAT16 && size > MAX_FAT16_MIB) ||
            (format.type == FORMAT_NTFS && (size < 64 || size > 16384)) ||
            (is_ext(format.type) && size > MAX_EXT2_MIB) ||
            !name || !*name || strlen(name) > 11)
            return CIEL_ERR_INVALID;
        for (const char *p = name; *p; p++)
            if (!(*p >= 'A' && *p <= 'Z') && !(*p >= '0' && *p <= '9') && *p != '_')
                return CIEL_ERR_INVALID;
        uint32_t at = plan.start * MIB_SECTORS, n = size * MIB_SECTORS;
        int r = 0;
        if (!format.quick)
            r = check_range(disk, plan.blank ? 0 : at, plan.blank ? disk->disk_sectors : n,
                            plan.blank, progress);
        else if (plan.blank) {
            /* A missing MBR is not proof of an empty device. Refuse
             * nonzero partition headers, boot records and backup GPTs. */
            r = check_range(disk, 0, MIB_SECTORS + 8, true, NULL);
            if (!r)
                r = check_range(disk, disk->disk_sectors - 64, 64, true, NULL);
        }
        if (r)
            return r;
        if (!transfer(disk, 0, buf, 1, false) || memcmp(buf, mbr, sizeof(mbr)))
            return CIEL_ERR_BUSY;
        if (plan.blank) {
            memcpy(mbr, plan.gpt ? GPT_MARKER : MARKER, sizeof(MARKER));
            put32(mbr + 440, serial());
            put16(mbr + 510, 0xaa55);
            if (plan.gpt) {
                uint8_t *p = mbr + TABLE;
                p[2] = 2;
                p[4] = 0xee;
                memset(p + 5, 255, 3);
                put32(p + 8, 1);
                put32(p + 12, disk->disk_sectors - 1);
            }
        }
        bool ext = is_ext(format.type), fat32 = format.type == FORMAT_FAT32;
        bool exfat = format.type == FORMAT_EXFAT;
        bool ntfs = format.type == FORMAT_NTFS;
        if (ext ? !format_ext(disk, at, size, name, buf, format.type == FORMAT_EXT4) :
            ntfs ? !format_ntfs(disk, at, n, serial() ^ at, name, buf) :
            exfat ? !format_exfat(disk, at, n, serial() ^ at, name, buf) :
                   !format_fat(disk, at, n, serial() ^ at, name, fat32))
            return CIEL_ERR_IO;
        if (plan.gpt) {
            gpt_entry_t *e = &entries[plan.slot];
            memcpy(e->type, ext ? linux_data : basic_data, 16);
            guid(e->guid, at);
            e->first = at;
            e->last = at + n - 1;
            for (unsigned i = 0; name[i]; i++)
                e->label[i] = name[i];
        } else {
            uint8_t *entry = mbr + TABLE + plan.slot * 16;
            entry[4] = ext ? 0x83 : (exfat || ntfs) ? 7 : fat32 ? 0x0c : size < 32 ? 4 : 6;
            put32(entry + 8, at);
            put32(entry + 12, n);
        }
    } else if (plan.gpt) {
        unsigned i = 0;
        while (i < GPT_ENTRIES && (!disk->start || entries[i].first != disk->start ||
               entries[i].last + 1 != disk->start + disk->sectors))
            i++;
        if (i == GPT_ENTRIES)
            return CIEL_ERR_INVALID;
        memset(&entries[i], 0, sizeof(*entries));
    } else {
        unsigned i = 0;
        for (; i < 4; i++) {
            uint8_t *entry = mbr + TABLE + i * 16;
            if (entry[4] && get32(entry + 8) == disk->start &&
                get32(entry + 12) == disk->sectors) {
                memset(entry, 0, 16);
                break;
            }
        }
        if (i == 4)
            return CIEL_ERR_INVALID;
    }
    /* Publish the table only after the new filesystem is durable. */
    if (plan.gpt && !write_gpt(disk, mbr))
        return CIEL_ERR_IO;
    put32(mbr + 16, checksum(mbr));
    if (!transfer(disk, 0, mbr, 1, true))
        return CIEL_ERR_IO;
    return action == CREATE && !format.skip_mount ?
        mount_new(disk, plan.start * MIB_SECTORS, format.mib * MIB_SECTORS) : 0;
}
