#include "diskman.h"

bool format_fat(const ciel_disk_info_t *disk, uint32_t at, unsigned sectors,
                uint32_t serial, const char *name, bool fat32, uint8_t buf[4096], const uint8_t *uuid)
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
    /* FAT only has a 32-bit serial. Keep the installed root UUID in
     * the unused boot code area, including the FAT32 backup sector. */
    if (uuid) {
        memcpy(boot + 96, "CIELFAT1", 8);
        memcpy(boot + 104, uuid, 16);
    }
    put16(boot + 510, 0xaa55);
    /* Fill both tables, root and FAT32 backups in one pass. Publish the
     * primary boot sector only after all metadata writes have completed. */
    for (unsigned i = 1; i < end;) {
        unsigned n = end - i > 8 ? 8 : end - i;
        memset(buf, 0, 4096);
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
