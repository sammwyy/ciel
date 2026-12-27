/* NTFS 3.1 data volumes. Keep the system files at fixed low LCNs, then
 * calculate the volume bitmap, sparse $BadClus stream and VBRs for the
 * actual partition. Only one 4 KiB page is resident. */
#include "diskman.h"
#include "ntfs_seed.h"
#include <sys/random.h>

static uint16_t get(const uint8_t *p) { return p[0] | p[1] << 8; }
static void word(uint8_t *p, uint16_t n) { memcpy(p, &n, 2); }
static void value(uint8_t *p, uint32_t n) { memcpy(p, &n, 4); }
static void quad(uint8_t *p, uint64_t n) { memcpy(p, &n, 8); }

static bool write_at(const ciel_disk_info_t *d, unsigned at, unsigned n, uint8_t *p)
{
    ciel_disk_io_t io = {.device = d->device, .lba = at, .sectors = n, .buffer = p};
    return !ciel_ioctl(0, CIEL_IOCTL_DISK_WRITE, (uintptr_t)&io);
}

static void template_block(unsigned lcn, uint8_t *p)
{
    memset(p, 0, 4096);
    const uint8_t *s = ntfs_seed;
    while (s < ntfs_seed + sizeof(ntfs_seed)) {
        const uint8_t *end = s + 4 + get(s + 2);
        if (get(s) == lcn) {
            for (s += 4; s < end; s += s[2] + 3)
                memcpy(p + get(s), s + 3, s[2]);
            break;
        }
        s = end;
    }
    if (lcn >= 2121)
        for (unsigned i = 0; i < 2048; i++)
            word(p + i*2, get(p + i*2) + (lcn - 2121) * 2048 + i);
}

static void empty_record(uint8_t *p, unsigned index)
{
    memset(p, 0, 1024);
    memcpy(p, "FILE", 4);
    word(p + 4, 48);
    word(p + 6, 3);
    word(p + 16, 1);
    word(p + 20, 56);
    value(p + 24, 64);
    value(p + 28, 1024);
    value(p + 44, index);
    word(p + 48, 1);
    value(p + 56, 0xffffffff);
    word(p + 510, 1);
    word(p + 1022, 1);
}

bool format_ntfs(const ciel_disk_info_t *d, unsigned at, unsigned count, uint32_t serial,
                 const char *label, uint8_t p[4096])
{
    if (count < 64 * 2048 || count > 16384 * 2048 || count % 8 || strlen(label) > 11)
        return false;
    unsigned clusters = (count - 1) / 8, bytes = (clusters + 63) / 64 * 8;
    unsigned pages = (bytes + 4095) / 4096;
    memset(p, 0, 4096);
    if (!write_at(d, at + 8, 8, p))
        return false;
    for (unsigned i = 2000; i < 2017; i++)
        if (!write_at(d, at + i*8, 8, p))
            return false;
    value(p, 0x0700ffff); /* system records 0..15 and 24..26 */
    if (!write_at(d, at + 16, 8, p))
        return false;
    for (unsigned lcn = 4; lcn < 68; lcn++) {
        template_block(lcn, p);
        for (unsigned i = 0; i < 4; i++) {
            unsigned index = (lcn - 4)*4 + i;
            uint8_t *r = p + i*1024;
            if (index >= 27)
                empty_record(r, index);
            if (index == 3) {
                value(r + 376, strlen(label) * 2);
                memset(r + 384, 0, 24);
                for (unsigned j = 0; label[j]; j++)
                    r[384 + j*2] = label[j];
            } else if (index == 6) {
                value(r + 216, pages * 4096);
                value(r + 224, bytes);
                uint8_t *a = r + 256;
                quad(a + 24, pages - 1);
                quad(a + 40, pages * 4096);
                quad(a + 48, bytes);
                quad(a + 56, bytes);
                a[64] = 0x21;
                a[65] = pages;
                word(a + 66, 2153);
            } else if (index == 8) {
                uint8_t *a = r + 288;
                quad(a + 24, clusters - 1);
                quad(a + 40, (uint64_t)clusters * 4096);
                quad(a + 48, (uint64_t)clusters * 4096);
                a[72] = 4;
                value(a + 73, clusters);
            }
        }
        if (!write_at(d, at + lcn * 8, 8, p) || (lcn == 4 && !write_at(d, at + 8191*8, 8, p)))
            return false;
    }
    for (unsigned lcn = 2051; lcn < 2153; lcn++) {
        template_block(lcn, p);
        if (lcn == 2053) {
            value(p + 272 + 56, pages * 4096);
            value(p + 272 + 64, bytes);
        }
        if (!write_at(d, at + lcn * 8, 8, p))
            return false;
    }
    for (unsigned i = 0; i < pages; i++) {
        memset(p, 0, 4096);
        for (unsigned j = 0; j < 32768; j++) {
            unsigned n = i * 32768 + j;
            if (n < 3 || (n >= 4 && n < 68) || (n >= 2000 && n < 2017) ||
                (n >= 2051 && n < 2153 + pages && n != 2055) ||
                (n >= 8191 && n < 8704) || n >= clusters)
                p[j / 8] |= 1 << (j % 8);
        }
        if (!write_at(d, at + (2153 + i)*8, 8, p))
            return false;
    }
    memset(p, 255, 4096); /* Empty Windows $LogFile. */
    for (unsigned i = 0; i < 512; i++)
        if (!write_at(d, at + (8192 + i)*8, 8, p))
            return false;
    memset(p, 0, 4096);
    memcpy(p, "\xeb\x52\x90NTFS    ", 11);
    word(p + 11, 512);
    p[13] = 8;
    p[21] = 0xf8;
    word(p + 24, 63);
    word(p + 26, 255);
    value(p + 28, at);
    value(p + 36, 0x00800080);
    quad(p + 40, count - 1);
    quad(p + 48, 4);
    quad(p + 56, 8191);
    p[64] = 246;
    p[68] = 1;
    if (getrandom(p + 72, 8, GRND_NONBLOCK) != 8)
        quad(p + 72, ((uint64_t)at << 32) | serial);
    memcpy(p + 84, "\xcd\x18", 2);
    memcpy(p + 96, "CIEL-NTFS-1", 11);
    word(p + 510, 0xaa55);
    return write_at(d, at + count - 1, 1, p) && write_at(d, at, 8, p);
}
