/* Classic EXT2 revision 1. Stream the descriptor table a page at a time;
 * sparse_super keeps the number of backup copies logarithmic. */
#include "diskman.h"
#include <sys/random.h>

enum { BLOCKS = 32768, DESCRIPTORS = 4096 / 32 };

static bool backup(unsigned group)
{
    if (group < 2)
        return true;
    for (unsigned prime = 3; prime <= 7; prime += 2) {
        unsigned n = group;
        while (!(n % prime))
            n /= prime;
        if (n == 1)
            return true;
    }
    return false;
}

static void word(uint8_t *p, uint16_t n) { memcpy(p, &n, sizeof(n)); }
static void value(uint8_t *p, uint32_t n) { memcpy(p, &n, sizeof(n)); }

static bool write_block(const ciel_disk_info_t *disk, uint64_t at, unsigned number, uint8_t *p)
{
    ciel_disk_io_t io = {.device = disk->device, .lba = at + (uint64_t)number * 8, .sectors = 8, .buffer = p};
    return !ciel_ioctl(0, CIEL_IOCTL_DISK_WRITE, (uintptr_t)&io);
}

static void bitmap(uint8_t *p, unsigned allocated, unsigned valid)
{
    memset(p, 0xff, 4096);
    memset(p, 0, valid / 8);
    memset(p, 0xff, allocated / 8);
    p[allocated / 8] = (1u << (allocated % 8)) - 1;
}

void volume_uuid(uint8_t *id, const ciel_disk_info_t *disk, uint64_t at, unsigned blocks)
{
    if (getrandom(id, 16, GRND_NONBLOCK) == 16)
        id[6] = (id[6] & 15) | 0x40;
    else {
        /* A volume ID is not a secret. Use a custom UUID on old PCs
         * without a randomness device; do not claim random UUID v4. */
        uint64_t now = 0;
        ciel_load_info_t ticks = {0};
        ciel_wall_time(&now);
        ciel_loadinfo(&ticks);
        value(id, ticks.uptime_ms);
        value(id + 4, now);
        value(id + 8, at);
        value(id + 12, disk->device ^ blocks ^ ciel_getpid());
        id[6] = (id[6] & 15) | 0x80;
    }
    id[8] = (id[8] & 63) | 0x80;
}

bool format_ext(const ciel_disk_info_t *disk, uint64_t at, unsigned mib,
                const char *label, uint8_t p[4096], bool extents, disk_progress_t progress)
{
    if (mib < 4 || mib > MAX_EXT2_MIB || at >= disk->disk_sectors ||
        (uint64_t)mib * 2048 > disk->disk_sectors - at)
        return false;
    unsigned blocks = mib * 256, groups = 1 + (blocks - 1) / BLOCKS;
    unsigned inodes = groups > 1024 ? 256 : 1024;
    unsigned metadata = 2 + inodes / 32;
    unsigned pages = (groups + DESCRIPTORS - 1) / DESCRIPTORS;
    if (backup(groups - 1) && blocks - (groups - 1)*BLOCKS <= 1 + pages + metadata) {
        blocks = --groups * BLOCKS;
        pages = (groups + DESCRIPTORS - 1) / DESCRIPTORS;
    }
    unsigned root = 1 + pages + metadata;
    unsigned journal = extents && mib >= 16 ? 1024 : 0;
    uint8_t sb[232] = {0};
    /* At most 131072 groups: 0, 1 and the powers of 3, 5 and 7. */
    unsigned mirrors[32], copies = 0;
    for (unsigned i = 0; i < groups; i++)
        if (backup(i))
            mirrors[copies++] = i;
    value(sb, groups * inodes);
    value(sb + 4, blocks);
    value(sb + 12, blocks - groups * metadata - copies * (pages + 1) - 1 - journal);
    value(sb + 16, groups * inodes - 10);
    value(sb + 24, 2);
    value(sb + 28, 2);
    value(sb + 32, BLOCKS);
    value(sb + 36, BLOCKS);
    value(sb + 40, inodes);
    word(sb + 54, 0xffff);
    word(sb + 56, 0xef53);
    word(sb + 58, 1);
    word(sb + 60, 2);
    value(sb + 76, 1);
    value(sb + 84, 11);
    word(sb + 88, 128);
    if (journal) {
        value(sb + 92, 4);
        value(sb + 224, 8);
    }
    value(sb + 96, extents ? 0x42 : 2); /* file types and optional ext4 extents */
    value(sb + 100, 3); /* sparse superblocks and large files */
    volume_uuid(sb + 104, disk, at, blocks);
    memcpy(sb + 120, label, strlen(label));

    for (unsigned page = 0; page < pages; page++) {
        if (progress && !progress(page, pages + groups, true))
            return false;
        memset(p, 0, 4096);
        for (unsigned j = 0; j < DESCRIPTORS; j++) {
            unsigned i = page * DESCRIPTORS + j;
            if (i >= groups)
                break;
            unsigned start = i * BLOCKS, first = backup(i) ? 1 + pages : 0;
            unsigned length = blocks - start < BLOCKS ? blocks - start : BLOCKS;
            uint8_t *g = p + j * 32;
            value(g, start + first);
            value(g + 4, start + first + 1);
            value(g + 8, start + first + 2);
            word(g + 12, length - first - metadata - (i ? 0 : 1 + journal));
            word(g + 14, inodes - (i ? 0 : 10));
            word(g + 16, !i);
        }
        for (unsigned i = 0; i < copies; i++)
            if (!write_block(disk, at, mirrors[i] * BLOCKS + 1 + page, p))
                return false;
    }

    /* Write the primary superblock last, after the root and backups. */
    for (unsigned i = groups; i-- > 0;) {
        if (progress && !(i % 16) && !progress(pages + groups - i - 1, pages + groups, true))
            return false;
        unsigned start = i * BLOCKS, first = backup(i) ? 1 + pages : 0;
        bitmap(p, first + metadata + (i ? 0 : 1 + journal),
               blocks - start < BLOCKS ? blocks - start : BLOCKS);
        if (!write_block(disk, at, start + first, p))
            return false;
        bitmap(p, i ? 0 : 10, inodes);
        if (!write_block(disk, at, start + first + 1, p))
            return false;
        memset(p, 0, 4096);
        if (!i) {
            uint8_t *inode = p + 128; /* inode 2 */
            word(inode, 0040755);
            value(inode + 4, 4096);
            word(inode + 26, 2);
            value(inode + 28, 8);
            if (extents) {
                value(inode + 32, 0x80000);
                word(inode + 40, 0xf30a);
                word(inode + 42, 1);
                word(inode + 44, 4);
                word(inode + 56, 1);
                value(inode + 60, root);
            } else
                value(inode + 40, root);
            if (journal) {
                inode = p + 7 * 128;
                word(inode, 0100600);
                value(inode + 4, journal * 4096);
                word(inode + 26, 1);
                value(inode + 28, journal * 8);
                value(inode + 32, 0x80000);
                word(inode + 40, 0xf30a);
                word(inode + 42, 1);
                word(inode + 44, 4);
                word(inode + 56, journal);
                value(inode + 60, root + 1);
            }
        }
        for (unsigned b = first + 2; b < first + metadata; b++) {
            if (!write_block(disk, at, start + b, p))
                return false;
            if (!i && b == first + 2)
                memset(p, 0, 4096);
        }
        if (!i) {
            value(p, 2);
            word(p + 4, 12);
            p[6] = 1;
            p[7] = 2;
            p[8] = '.';
            value(p + 12, 2);
            word(p + 16, 4084);
            p[18] = p[19] = 2;
            p[20] = p[21] = '.';
            if (!write_block(disk, at, root, p))
                return false;
            memset(p, 0, 4096);
            if (journal) {
                /* The empty journal has no live transactions. Invalidate
                 * the first descriptor before publishing its superblock. */
                if (!write_block(disk, at, root + 2, p))
                    return false;
                value(p, __builtin_bswap32(0xc03b3998));
                value(p + 4, __builtin_bswap32(4));
                value(p + 12, __builtin_bswap32(4096));
                value(p + 16, __builtin_bswap32(journal));
                value(p + 20, __builtin_bswap32(1));
                value(p + 24, __builtin_bswap32(1));
                memcpy(p + 48, sb + 104, 16);
                value(p + 64, __builtin_bswap32(1));
                if (!write_block(disk, at, root + 1, p))
                    return false;
                memset(p, 0, 4096);
            }
        }
        if (!first)
            continue;
        word(sb + 90, i);
        memcpy(p + (i ? 0 : 1024), sb, sizeof(sb));
        if (!write_block(disk, at, start, p))
            return false;
    }
    return true;
}
