#include <ciel/mm/heap.h>
#include <ciel/fs/partition.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

/* Only occupied spans are retained. EBR sectors participate in the same
 * overlap check as data, which also rejects cyclic EBR chains. */
typedef struct extent {
    uint64_t start, end;
    unsigned number;
    uint8_t guid[16];
    char name[64];
    struct extent *next;
} extent_t;

static uint32_t u32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint64_t u64(const uint8_t *p)
{
    return ((uint64_t)u32(p + 4) << 32) | u32(p);
}

uint32_t partition_crc(uint32_t v, const uint8_t *p, unsigned n)
{
    while (n--) {
        v ^= *p++;
        for (unsigned i = 0; i < 8; i++)
            v = (v >> 1) ^ (0xedb88320u & -(v & 1));
    }
    return v;
}

static void clear(extent_t **list)
{
    while (*list) {
        extent_t *e = *list;
        *list = e->next;
        kfree(e);
    }
}

static fs_result_t add(extent_t **list, unsigned number, uint64_t at,
                       uint64_t length, uint64_t limit, const uint8_t *guid)
{
    static const uint8_t zero[16];
    if (!at || !length || at >= limit || length > limit - at ||
        (guid && !memcmp(guid, zero, 16)))
        return FS_ERR_CORRUPT;
    for (extent_t *e = *list; e; e = e->next)
        if ((e->start < at + length && at < e->end) || (guid && !memcmp(guid, e->guid, 16)))
            return FS_ERR_CORRUPT;
    extent_t *e = kcalloc(1, sizeof(*e));
    if (!e)
        return FS_ERR_NOMEM;
    e->start = at;
    e->end = at + length;
    e->number = number;
    if (guid) {
        memcpy(e->guid, guid, 16);
        for (unsigned i = 0; i < 36; i++) {
            const uint8_t *ch = guid + 40 + i * 2;
            if (!ch[0] && !ch[1])
                break;
            e->name[i] = !ch[1] && ch[0] >= 32 && ch[0] < 127 ? ch[0] : '_';
        }
    }
    e->next = *list;
    *list = e;
    return FS_OK;
}

/* Exclude the header and array locations, which differ between mirrors. */
typedef struct {
    uint8_t geometry[32], entries[12];
} gpt_identity_t;

static fs_result_t gpt(block_device_t *d, uint64_t lba, extent_t **list, gpt_identity_t *identity)
{
    uint8_t h[92], part[128];
    static const uint8_t zero[16];
    uint32_t sector = d->sector_size;
    uint64_t last = d->sector_count - 1;
    if (!block_bytes(d, lba * sector, h, sizeof(h)))
        return FS_ERR_IO;
    if (memcmp(h, "EFI PART", 8) || u32(h + 8) != 0x10000 || u32(h + 12) != sizeof(h) ||
        u32(h + 20) || u64(h + 24) != lba || u64(h + 32) != (lba == 1 ? last : 1) ||
        !memcmp(h + 56, zero, 16))
        return FS_ERR_CORRUPT;
    uint32_t check = u32(h + 16);
    memset(h + 16, 0, 4);
    if (~partition_crc(~0u, h, sizeof(h)) != check)
        return FS_ERR_CORRUPT;
    uint64_t lo = u64(h + 40), hi = u64(h + 48), table = u64(h + 72);
    uint32_t count = u32(h + 80), width = u32(h + 84);
    uint64_t bytes = (uint64_t)count * width, sectors = (bytes + sector - 1) / sector;
    if (!count || width < 128 || (width & (width - 1)) || lo > hi || hi >= last ||
        sectors > last || lo < 2 + sectors || hi >= last - sectors || table >= last ||
        (lba == 1 ? (table < 2 || table > lo - sectors) : (table <= hi || table > last - sectors)))
        return FS_ERR_CORRUPT;
    uint32_t sum = ~0u;
    for (uint64_t pos = 0; pos < bytes; pos += sizeof(part)) {
        if (!block_bytes(d, table * sector + pos, part, sizeof(part)))
            return FS_ERR_IO;
        sum = partition_crc(sum, part, sizeof(part));
        if (!list || pos % width || !memcmp(part, zero, 16))
            continue;
        uint64_t begin = u64(part + 32), end = u64(part + 40);
        if (begin < lo || end > hi || end < begin)
            return FS_ERR_CORRUPT;
        fs_result_t r = add(list, pos / width + 1, begin, end - begin + 1, hi + 1, part + 16);
        if (r)
            return r;
    }
    if (~sum != u32(h + 88))
        return FS_ERR_CORRUPT;
    memcpy(identity->geometry, h + 40, sizeof(identity->geometry));
    memcpy(identity->entries, h + 80, sizeof(identity->entries));
    return FS_OK;
}

static bool extended(unsigned type)
{
    return type == 5 || type == 0x0f || type == 0x85;
}

static fs_result_t mbr(block_device_t *d, uint8_t *table, extent_t **list)
{
    uint64_t base = 0, limit = 0;
    for (unsigned i = 0; i < 4; i++) {
        uint8_t *p = table + i * 16;
        if (!p[4])
            continue;
        uint64_t at = u32(p + 8), n = u32(p + 12);
        if ((p[0] & 0x7f) || !at || !n || at >= d->sector_count ||
            n > d->sector_count - at || p[4] == 0xee)
            return FS_ERR_CORRUPT;
        if (extended(p[4])) {
            if (base)
                return FS_ERR_CORRUPT;
            base = at;
            limit = at + n;
        } else {
            fs_result_t r = add(list, i + 1, at, n, d->sector_count, NULL);
            if (r)
                return r;
        }
    }
    for (extent_t *e = *list; e; e = e->next)
        if (e->start < limit && e->end > base)
            return FS_ERR_CORRUPT;
    uint64_t ebr = base;
    unsigned number = 5;
    while (ebr) {
        fs_result_t r = add(list, 0, ebr, 1, limit, NULL);
        if (r)
            return r;
        if (!block_bytes(d, ebr * d->sector_size + 446, table, 66))
            return FS_ERR_IO;
        if (table[64] != 0x55 || table[65] != 0xaa || !table[4] || extended(table[4]) ||
            table[4] == 0xee || table[36] || table[52])
            return FS_ERR_CORRUPT;
        r = add(list, number++, ebr + u32(table + 8), u32(table + 12), limit, NULL);
        if (r || !table[20])
            return r;
        ebr = base + u32(table + 24);
        if (!extended(table[20]) || ebr >= limit || !u32(table + 28) || u32(table + 28) > limit - ebr)
            return FS_ERR_CORRUPT;
    }
    return *list ? FS_OK : FS_ERR_FORMAT;
}

fs_result_t partition_scan(block_device_t *d, partition_fn visit, void *ctx)
{
    if (!d || !visit || d->parent || (d->sector_size != 512 && d->sector_size != 4096) ||
        d->sector_count > ~(uint64_t)0 / d->sector_size)
        return FS_ERR_UNSUPPORTED;
    uint8_t sector[72];
    if (!block_bytes(d, 440, sector, sizeof(sector)))
        return FS_ERR_IO;
    if (sector[70] != 0x55 || sector[71] != 0xaa)
        return FS_ERR_FORMAT;
    uint32_t signature = u32(sector);
    extent_t *list = NULL;
    fs_result_t r;
    unsigned protective = 0, occupied = 0;
    for (unsigned i = 0; i < 4; i++) {
        occupied += sector[10 + i * 16] != 0;
        if (sector[10 + i * 16] == 0xee) {
            uint64_t length = d->sector_count - 1;
            if (u32(sector + 14 + i * 16) != 1 ||
                u32(sector + 18 + i * 16) != (length > UINT32_MAX ? UINT32_MAX : length))
                return FS_ERR_CORRUPT;
            protective++;
        }
    }
    if (protective) {
        if (occupied != 1 || d->sector_count < 6)
            return FS_ERR_CORRUPT;
        gpt_identity_t primary, backup;
        r = gpt(d, 1, &list, &primary);
        if (r == FS_ERR_CORRUPT || r == FS_ERR_IO) {
            clear(&list);
            r = gpt(d, d->sector_count - 1, &list, &backup);
        } else if (!r && !gpt(d, d->sector_count - 1, NULL, &backup) &&
                   memcmp(&primary, &backup, sizeof(primary)))
            r = FS_ERR_CORRUPT;
    } else {
        r = mbr(d, sector + 6, &list);
    }
    if (!r) {
        extent_t *ordered = NULL;
        while (list) {
            extent_t *next = list->next;
            list->next = ordered;
            ordered = list;
            list = next;
        }
        list = ordered;
        for (extent_t *e = list; e; e = e->next) {
            if (!e->number)
                continue;
            block_device_t p = { .parent = d, .start_lba = e->start,
                .sector_size = d->sector_size, .sector_count = e->end - e->start,
                .read_only = d->read_only, .disk_signature = signature,
                .write = d->write, .flush = d->flush };
            memcpy(p.guid, e->guid, 16);
            strlcpy(p.partition_name, e->name, sizeof(p.partition_name));
            ksnprintf(p.name, sizeof(p.name), "%.18sp%u", d->name, e->number);
            if (!visit(&p, ctx))
                break;
        }
    }
    clear(&list);
    return r;
}
