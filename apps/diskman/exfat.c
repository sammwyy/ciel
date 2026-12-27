#include "diskman.h"
#include <ff.h>
#include <diskio.h>

/* Present only the selected extent to the formatter. Diskman owns the
 * partition table; FatFs must not partition or repartition the disk. */
DWORD ciel_format_serial, ciel_format_offset;
static unsigned device, length;

DSTATUS disk_status(BYTE id) { return id || !length ? STA_NOINIT : 0; }
DSTATUS disk_initialize(BYTE id) { return disk_status(id); }

static DRESULT sectors(BYTE id, void *data, LBA_t lba, UINT count, unsigned request)
{
    if (disk_status(id) || lba >= length || count > length - lba)
        return RES_PARERR;
    while (count) {
        unsigned n = count > 8 ? 8 : count;
        ciel_disk_io_t io = {.device = device, .lba = ciel_format_offset + lba,
                             .sectors = n, .buffer = data};
        if (ciel_ioctl(0, request, (uintptr_t)&io))
            return RES_ERROR;
        lba += n;
        count -= n;
        data = (BYTE *)data + n * 512;
    }
    return RES_OK;
}

DRESULT disk_read(BYTE id, BYTE *data, LBA_t lba, UINT n)
{
    return sectors(id, data, lba, n, CIEL_IOCTL_DISK_READ);
}

DRESULT disk_write(BYTE id, const BYTE *data, LBA_t lba, UINT n)
{
    return sectors(id, (void *)data, lba, n, CIEL_IOCTL_DISK_WRITE);
}

DRESULT disk_ioctl(BYTE id, BYTE cmd, void *arg)
{
    if (disk_status(id))
        return RES_NOTRDY;
    if (cmd == GET_SECTOR_COUNT)
        *(LBA_t *)arg = length;
    else if (cmd != CTRL_SYNC) /* Each disk ioctl already flushes. */
        return RES_PARERR;
    return RES_OK;
}

bool format_exfat(const ciel_disk_info_t *d, unsigned at, unsigned count, uint32_t serial,
                  const char *label, uint8_t buf[4096])
{
    device = d->device;
    length = count;
    ciel_format_offset = at;
    ciel_format_serial = serial;
    MKFS_PARM opt = {.fmt = FM_EXFAT | FM_SFD, .align = 8, .n_fat = 1};
    FATFS fs;
    bool ok = !f_mkfs("0:", &opt, buf, 4096) && !f_mount(&fs, "0:", 1) &&
              fs.fs_type == FS_EXFAT && !f_setlabel(label);
    f_unmount("0:");
    length = 0;
    return ok;
}
