/* Classic little-endian EXT2 revision 1. Every group has a superblock
 * and a copy of the descriptor table, which fits in one 4 KiB block. */
#include "diskman.h"
#include <sys/random.h>

enum { BLOCKS = 32768, INODES = 1024, TABLE = 4, ROOT = TABLE + INODES / 32 };
_Static_assert(MAX_EXT2_MIB / 128 * 32 <= 4096, "EXT2 descriptor block capacity");

static void word(uint8_t *p, uint16_t n) { memcpy(p, &n, sizeof(n)); }
static void value(uint8_t *p, uint32_t n) { memcpy(p, &n, sizeof(n)); }

static bool write_block(const ciel_disk_info_t *disk, unsigned at, unsigned number, uint8_t *p)
{
    ciel_disk_io_t io = {.device = disk->device, .lba = at + number * 8, .sectors = 8, .buffer = p};
    return !ciel_ioctl(0, CIEL_IOCTL_DISK_WRITE, (uintptr_t)&io);
}

static void bitmap(uint8_t *p, unsigned allocated, unsigned valid)
{
    memset(p, 0xff, 4096);
    memset(p, 0, valid / 8);
    memset(p, 0xff, allocated / 8);
    p[allocated / 8] = (1u << (allocated % 8)) - 1;
}

bool format_ext(const ciel_disk_info_t *disk, unsigned at, unsigned mib,
                const char *label, uint8_t p[4096], bool extents)
{
    if (mib < 4 || mib > MAX_EXT2_MIB)
        return false;
    unsigned blocks = mib * 256, groups = (blocks + BLOCKS - 1) / BLOCKS;
    unsigned journal = extents && mib >= 16 ? 1024 : 0;
    uint8_t sb[232] = {0};
    value(sb, groups * INODES);
    value(sb + 4, blocks);
    value(sb + 12, blocks - groups * ROOT - 1 - journal);
    value(sb + 16, groups * INODES - 10);
    value(sb + 24, 2);
    value(sb + 28, 2);
    value(sb + 32, BLOCKS);
    value(sb + 36, BLOCKS);
    value(sb + 40, INODES);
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
    value(sb + 100, 2); /* large files */
    if (getrandom(sb + 104, 16, GRND_NONBLOCK) == 16)
        sb[110] = (sb[110] & 15) | 0x40;
    else {
        /* A volume ID is not a secret. Use a custom UUID on old PCs
         * without a randomness device; do not claim random UUID v4. */
        uint64_t now = 0;
        ciel_load_info_t ticks = {0};
        ciel_wall_time(&now);
        ciel_loadinfo(&ticks);
        value(sb + 104, ticks.uptime_ms);
        value(sb + 108, now);
        value(sb + 112, at);
        value(sb + 116, disk->device ^ blocks ^ ciel_getpid());
        sb[110] = (sb[110] & 15) | 0x80;
    }
    sb[112] = (sb[112] & 63) | 0x80;
    memcpy(sb + 120, label, strlen(label));

    memset(p, 0, 4096);
    for (unsigned i = 0; i < groups; i++) {
        unsigned start = i * BLOCKS;
        unsigned length = blocks - start < BLOCKS ? blocks - start : BLOCKS;
        uint8_t *g = p + i * 32;
        value(g, start + 2);
        value(g + 4, start + 3);
        value(g + 8, start + TABLE);
        word(g + 12, length - ROOT - (i ? 0 : 1 + journal));
        word(g + 14, INODES - (i ? 0 : 10));
        word(g + 16, !i);
    }
    for (unsigned i = 0; i < groups; i++)
        if (!write_block(disk, at, i * BLOCKS + 1, p))
            return false;

    /* Write the primary superblock last, after the root and backups. */
    for (unsigned i = groups; i-- > 0;) {
        unsigned start = i * BLOCKS;
        bitmap(p, ROOT + (i ? 0 : 1 + journal), blocks - start < BLOCKS ? blocks - start : BLOCKS);
        if (!write_block(disk, at, start + 2, p))
            return false;
        bitmap(p, i ? 0 : 10, INODES);
        if (!write_block(disk, at, start + 3, p))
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
                value(inode + 60, ROOT);
            } else
                value(inode + 40, ROOT);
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
                value(inode + 60, ROOT + 1);
            }
        }
        for (unsigned b = TABLE; b < ROOT; b++) {
            if (!write_block(disk, at, start + b, p))
                return false;
            if (!i && b == TABLE)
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
            if (!write_block(disk, at, ROOT, p))
                return false;
            memset(p, 0, 4096);
            if (journal) {
                /* The empty journal has no live transactions. Invalidate
                 * the first descriptor before publishing its superblock. */
                if (!write_block(disk, at, ROOT + 2, p))
                    return false;
                value(p, __builtin_bswap32(0xc03b3998));
                value(p + 4, __builtin_bswap32(4));
                value(p + 12, __builtin_bswap32(4096));
                value(p + 16, __builtin_bswap32(journal));
                value(p + 20, __builtin_bswap32(1));
                value(p + 24, __builtin_bswap32(1));
                memcpy(p + 48, sb + 104, 16);
                value(p + 64, __builtin_bswap32(1));
                if (!write_block(disk, at, ROOT + 1, p))
                    return false;
                memset(p, 0, 4096);
            }
        }
        word(sb + 90, i);
        memcpy(p + (i ? 0 : 1024), sb, sizeof(sb));
        if (!write_block(disk, at, start, p))
            return false;
    }
    return true;
}
