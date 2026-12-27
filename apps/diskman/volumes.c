#include "diskman.h"

/* Only edit our own simple primary tables. Never infer free space from a
 * failed probe, an empty-looking boot sector or a foreign partition table. */
#define MIB_SECTORS 2048u
#define TABLE 446
#define MARKER "CIEL-MBR-1"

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
    uint32_t sum = 2166136261u;
    for (unsigned i = 440; i < 512; i++)
        sum = (sum ^ mbr[i]) * 16777619u;
    return sum;
}

typedef struct {
    unsigned slot, start, length, count;
    bool blank;
} layout_t;

static bool inspect(const ciel_disk_info_t *disk, uint8_t *mbr, layout_t *plan, unsigned gap)
{
    if ((disk->flags & CIEL_DISK_PROTECTED) || disk->sector_size != 512 ||
        disk->disk_sectors < 5 * MIB_SECTORS || disk->disk_sectors > UINT32_MAX ||
        !transfer(disk, 0, mbr, 1, false))
        return false;
    plan->blank = zeroes(mbr, 512);
    if (!plan->blank && (memcmp(mbr, MARKER, sizeof(MARKER)) ||
        get16(mbr + 510) != 0xaa55 || get32(mbr + 16) != checksum(mbr)))
        return false;
    unsigned end = disk->disk_sectors / MIB_SECTORS;
    /* Sort the four MBR extents, not a bitmap proportional to disk size. */
    struct extent { unsigned start, end; } used[4];
    for (unsigned i = 0; i < 4; i++) {
        uint8_t *entry = mbr + TABLE + 16 * i;
        if (zeroes(entry, 16)) {
            if (plan->count == i)
                plan->slot = i;
            continue;
        }
        uint32_t at = get32(entry + 8), n = get32(entry + 12);
        if (entry[0] || (entry[4] != 4 && entry[4] != 6) || at % MIB_SECTORS ||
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
        if (plan->count < 4 && run >= 4 && run > plan->length && (!gap || cursor == gap)) {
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
        if (!disk->info.start && (disk->info.flags & CIEL_DISK_IDLE))
            disk->free_mib = plan.length;
    }
    return r;
}

static int verify_empty(const ciel_disk_info_t *disk, disk_progress_t progress)
{
    static uint8_t buf[4096];
    for (unsigned at = 0; at < disk->disk_sectors;) {
        if (progress && !(at % (4 * MIB_SECTORS)) &&
            !progress(at / MIB_SECTORS, disk->disk_sectors / MIB_SECTORS))
            return DISK_CANCELLED;
        unsigned n = disk->disk_sectors - at;
        if (n > 8)
            n = 8;
        if (!transfer(disk, at, buf, n, false))
            return CIEL_ERR_IO;
        if (!zeroes(buf, n * 512))
            return CIEL_ERR_NOT_EMPTY;
        at += n;
    }
    return 0;
}

static bool format_fat16(const ciel_disk_info_t *disk, uint32_t at, unsigned sectors,
                         uint32_t serial, const char *name)
{
    unsigned per = 1;
    while (sectors / per > 65524)
        per *= 2;
    unsigned fat = (sectors / per + 257) / 256;
    uint8_t boot[512] = {0xeb, 0x3c, 0x90};
    memcpy(boot + 3, "CIEL    ", 8);
    put16(boot + 11, 512);
    boot[13] = per;
    put16(boot + 14, 1);
    boot[16] = 2;
    put16(boot + 17, 512);
    if (sectors < 65536)
        put16(boot + 19, sectors);
    else
        put32(boot + 32, sectors);
    boot[21] = 0xf8;
    put16(boot + 22, fat);
    put16(boot + 24, 63);
    put16(boot + 26, 255);
    put32(boot + 28, at);
    boot[36] = 0x80;
    boot[38] = 0x29;
    put32(boot + 39, serial);
    memset(boot + 43, ' ', 11);
    memcpy(boot + 43, name, strlen(name));
    memcpy(boot + 54, "FAT16   ", 8);
    put16(boot + 510, 0xaa55);
    uint8_t buf[512] = {0};
    for (unsigned i = 0; i < 2 * fat + 32; i++) {
        if (!i || i == fat)
            put32(buf, 0xfffffff8);
        if (i == 2 * fat) {
            memcpy(buf, boot + 43, 11);
            buf[11] = 8;
        }
        if (!transfer(disk, at + 1 + i, buf, 1, true))
            return false;
        memset(buf, 0, 12);
    }
    return transfer(disk, at, boot, 1, true);
}

int disk_operate(const disk_t *target, unsigned action, const char *name, unsigned size,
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
        if (disk->start || size < 4 || size > plan.length || size > MAX_FAT16_MIB || !name || !*name ||
            strlen(name) > 11)
            return CIEL_ERR_INVALID;
        for (const char *p = name; *p; p++)
            if (!(*p >= 'A' && *p <= 'Z') && !(*p >= '0' && *p <= '9') && *p != '_')
                return CIEL_ERR_INVALID;
        if (plan.blank) {
            int r = verify_empty(disk, progress);
            if (r)
                return r;
            /* Another manager could have initialized the device during a long scan. */
            if (!transfer(disk, 0, mbr, 1, false) || !zeroes(mbr, sizeof(mbr)))
                return CIEL_ERR_BUSY;
            memcpy(mbr, MARKER, sizeof(MARKER));
            put32(mbr + 440, serial());
            put16(mbr + 510, 0xaa55);
        }
        uint32_t at = plan.start * MIB_SECTORS, n = size * MIB_SECTORS;
        if (!format_fat16(disk, at, n, serial() ^ at, name))
            return CIEL_ERR_IO;
        uint8_t *entry = mbr + TABLE + plan.slot * 16;
        entry[4] = size < 32 ? 4 : 6;
        put32(entry + 8, at);
        put32(entry + 12, n);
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
    /* Publish the table only after both FAT copies and the root are durable. */
    put32(mbr + 16, checksum(mbr));
    return transfer(disk, 0, mbr, 1, true) ? 0 : CIEL_ERR_IO;
}
