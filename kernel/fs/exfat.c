/* FatFs only sees the VFS partition, never the physical disk or a user path.
 * All calls, including the logical drive registry, run on the BSP. */
#include <ciel/fs/fat.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>
#include <ff.h>
#include <diskio.h>

typedef struct {
    FATFS fs;
    char drive[3];
    bool dirty;
} exfat_t;

static mount_t *drives[FF_VOLUMES];

DSTATUS disk_status(BYTE id)
{
    mount_t *m = id < FF_VOLUMES ? drives[id] : NULL;
    if (!m || m->failed || !storage_online(m))
        return STA_NOINIT;
    return m->writable ? 0 : STA_PROTECT;
}

DSTATUS disk_initialize(BYTE id) { return disk_status(id); }

DRESULT disk_read(BYTE id, BYTE *p, LBA_t lba, UINT count)
{
    if (disk_status(id) & STA_NOINIT)
        return RES_NOTRDY;
    return block_bytes(drives[id]->device, (uint64_t)lba * 512, p, count * 512) ? RES_OK : RES_ERROR;
}

static bool mark(mount_t *m, bool dirty)
{
    uint8_t flags;
    if (!block_bytes(m->device, 106, &flags, 1))
        return false;
    flags = (flags & ~2u) | (dirty ? 2 : 0);
    if (!block_store(m->device, 106, &flags, 1) || !block_flush(m->device))
        return false;
    ((exfat_t *)m->data)->dirty = dirty;
    return true;
}

DRESULT disk_write(BYTE id, const BYTE *p, LBA_t lba, UINT count)
{
    if (disk_status(id))
        return RES_WRPRT;
    mount_t *m = drives[id];
    exfat_t *v = m->data;
    if ((!v->dirty && !mark(m, true)) ||
        !block_store(m->device, (uint64_t)lba * 512, p, count * 512) ||
        (!lba && !mark(m, true))) {
        m->failed = true;
        return RES_ERROR;
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE id, BYTE command, void *arg)
{
    (void)arg;
    if (command != CTRL_SYNC || (disk_status(id) & STA_NOINIT))
        return RES_PARERR;
    if (block_flush(drives[id]->device))
        return RES_OK;
    drives[id]->failed = true;
    return RES_ERROR;
}

static fs_result_t sync_volume(mount_t *m)
{
    exfat_t *v = m->data;
    if (m->failed || (v->dirty && (!block_flush(m->device) || !mark(m, false)))) {
        m->failed = true;
        return FS_ERR_IO;
    }
    return FS_OK;
}

static fs_result_t result(FRESULT r)
{
    switch (r) {
    case FR_OK: return FS_OK;
    case FR_NO_FILE: case FR_NO_PATH: return FS_ERR_NOENT;
    case FR_EXIST: return FS_ERR_EXIST;
    case FR_INVALID_NAME: return FS_ERR_INVAL;
    case FR_WRITE_PROTECTED: return FS_ERR_ROFS;
    case FR_DENIED: return FS_ERR_ACCESS;
    case FR_NOT_ENOUGH_CORE: return FS_ERR_NOMEM;
    case FR_INT_ERR: case FR_NO_FILESYSTEM: return FS_ERR_CORRUPT;
    default: return FS_ERR_IO;
    }
}

static fs_result_t mount_volume(mount_t *m)
{
    uint8_t p[512];
    if (m->device->sector_size != 512)
        return FS_ERR_FORMAT;
    if (!block_bytes(m->device, 0, p, sizeof(p)))
        return FS_ERR_IO;
    if (memcmp(p + 3, "EXFAT   ", 8))
        return FS_ERR_FORMAT;
    if (p[108] != 9 || p[109] > 15 || p[110] != 1)
        return FS_ERR_UNSUPPORTED;
    if (!memcmp(p + 128, "CIELFAT1", 8))
        memcpy(m->uuid, p + 136, sizeof(m->uuid));
    uint64_t len = get32(p + 72) | (uint64_t)get32(p + 76) << 32;
    uint32_t count = get32(p + 92), heap = get32(p + 88);
    uint32_t fat = get32(p + 80), size = get32(p + 84), root = get32(p + 96);
    if (fat < 24 || fat >= heap || size > heap - fat || (uint64_t)size * 128 < count + 2ULL ||
        len > m->device->sector_count || heap >= len || count > ((len - heap) >> p[109]) ||
        root < 2 || root - 2 >= count)
        return FS_ERR_CORRUPT;
    m->needs_recovery = (p[106] & 6) != 0;
    if (m->writable && m->needs_recovery)
        return FS_ERR_CORRUPT;
    uint32_t sum = 0;
    for (unsigned s = 0; s < 12; s++) {
        if (s && !block_bytes(m->device, s * 512, p, sizeof(p)))
            return FS_ERR_IO;
        if (s == 11) {
            for (unsigned i = 0; i < 512; i += 4)
                if (get32(p + i) != sum)
                    return FS_ERR_CORRUPT;
        } else for (unsigned i = 0; i < 512; i++)
            if (s || (i != 106 && i != 107 && i != 112))
                sum = ((sum >> 1) | (sum << 31)) + p[i];
    }
    unsigned id = 0;
    while (id < FF_VOLUMES && drives[id])
        id++;
    if (id == FF_VOLUMES)
        return FS_ERR_BUSY;
    exfat_t *v = kcalloc(1, sizeof(*v));
    if (!v)
        return FS_ERR_NOMEM;
    drives[id] = m;
    m->data = v;
    v->drive[0] = '0' + id;
    v->drive[1] = ':';
    FRESULT r = f_mount(&v->fs, v->drive, 1);
    if (r != FR_OK)
        return result(r);
    if (v->fs.fs_type != FS_EXFAT || v->fs.volbase)
        return FS_ERR_CORRUPT;
    m->root->vnode.id = root;
    return result(f_getlabel(v->drive, m->label, &m->serial));
}

static void unmount_volume(mount_t *m)
{
    exfat_t *v = m->data;
    if (v) {
        f_unmount(v->drive);
        drives[v->drive[0] - '0'] = NULL;
        kfree(v);
    }
}

static char *path(const fs_node_t *n, char *buf, const char *leaf)
{
    mount_t *m = n->vnode.mount;
    exfat_t *v = m->data;
    char *p = buf + FS_PATH_MAX - 1;
    *p = 0;
    while (leaf || n != m->root) {
        const char *part = leaf ? leaf : n->name;
        size_t len = strlen(part);
        if (len + 3 > (size_t)(p - buf) || !len || part[len - 1] == '.' || part[len - 1] == ' ' ||
            strchr(part, '/') || strchr(part, '\\') || strchr(part, ':'))
            return NULL;
        p -= len;
        memcpy(p, part, len);
        *--p = '/';
        if (!leaf) {
            /* The visible /system, /apps and /users/<name> are projected
             * out of the private root. Their physical paths are unchanged. */
            if (n->mountpoint && n->parent && n->parent->vnode.mount != m) {
                if (n->parent != fs_root()) {
                    if (n->parent->parent != fs_root() || strcmp(n->parent->name, "users") ||
                        p - buf < 8)
                        return NULL;
                    p -= 6;
                    memcpy(p, "/users", 6);
                }
                n = m->root;
            } else {
                n = n->parent;
                if (!n || n->vnode.mount != m)
                    return NULL;
            }
        }
        leaf = NULL;
    }
    p -= 2;
    memcpy(p, v->drive, 2);
    return p;
}

static fs_result_t next(const fs_node_t *dir, fs_iter_t *it)
{
    if (it->pos == UINT32_MAX)
        return FS_ERR_NOENT;
    char buf[FS_PATH_MAX], *p = path(dir, buf, NULL);
    if (!p)
        return FS_ERR_NAMETOOLONG;
    DIR d;
    FILINFO info;
    FRESULT r = f_opendir(&d, p);
    if (r)
        return result(r);
    if (it->pos)
        r = f_seekdir(&d, it->pos);
    if (!r)
        r = f_readdir(&d, &info);
    f_closedir(&d);
    if (r || !*info.fname)
        return r ? result(r) : FS_ERR_NOENT;
    fs_node_t *n = &it->entry;
    if (strlen(info.fname) >= FS_NAME_MAX)
        return FS_ERR_NAMETOOLONG;
    if (!path(dir, buf, info.fname))
        return FS_ERR_INVAL;
    strcpy(n->name, info.fname);
    n->readonly = info.fattrib & AM_RDO;
    n->type = info.fattrib & AM_DIR ? FS_DIR : FS_FILE;
    n->vnode.id = n->location = ((uint64_t)(d.obj.sclust + 1) << 32) | it->pos;
    n->size = info.fsize;
    n->revision = ((uint32_t)info.fdate << 16) | info.ftime;
    it->recorded_date = fs_calendar_date(1980 + (info.fdate >> 9), (info.fdate >> 5) & 15, info.fdate & 31);
    it->pos = d.sect ? d.dptr : UINT32_MAX;
    return FS_OK;
}

static fs_result_t initialize_to(FIL *f, uint64_t size)
{
    FRESULT r = f_lseek(f, f->valid);
    if (r)
        return result(r);
    static const uint8_t zeros[512];
    while (size > f->valid) {
        unsigned n = size - f->valid < 512 ? size - f->valid : 512, done;
        r = f_write(f, zeros, n, &done);
        if (r || done != n)
            return r ? result(r) : FS_ERR_NOSPACE;
    }
    return FS_OK;
}

static int transfer(fs_node_t *n, fs_cursor_t *cursor, uint64_t off, void *data, size_t len, bool write)
{
    (void)cursor;
    char buf[FS_PATH_MAX], *p = path(n, buf, NULL);
    if (!p)
        return -FS_ERR_NAMETOOLONG;
    FIL f;
    fs_result_t r = result(f_open(&f, p, write ? FA_WRITE : FA_READ));
    if (r)
        return -(int)r;
    unsigned done = 0;
    if (!data && off < f_size(&f)) {
        r = result(f_lseek(&f, off));
        if (!r)
            r = result(f_truncate(&f));
    } else if (write && off > f.valid)
        r = initialize_to(&f, off);
    else
        r = result(f_lseek(&f, off));
    if (!r && data)
        r = result(write ? f_write(&f, data, len, &done) : f_read(&f, data, len, &done));
    if (!r && !write && done < len && off + done >= f.valid && off < f_size(&f)) {
        size_t end = f_size(&f) - off < len ? f_size(&f) - off : len;
        memset((uint8_t *)data + done, 0, end - done);
        done = end;
    }
    if (write)
        n->size = f_size(&f);
    FRESULT close = f_close(&f);
    if (close)
        return -(int)result(close);
    if (!r && len && !done)
        r = write ? FS_ERR_NOSPACE : FS_ERR_IO;
    return r ? -(int)r : (int)done;
}

static fs_result_t resize(fs_node_t *n, uint64_t size)
{
    return -transfer(n, NULL, size, NULL, 0, true);
}

static fs_result_t create(fs_node_t *dir, fs_node_t *n)
{
    char buf[FS_PATH_MAX], *p = path(dir, buf, n->name);
    if (!p)
        return FS_ERR_INVAL;
    n->vnode.id = (1ULL << 63) | fs_generation();
    if (n->type == FS_DIR)
        return result(f_mkdir(p));
    FIL f;
    FRESULT r = f_open(&f, p, FA_CREATE_NEW | FA_WRITE);
    return result(r ? r : f_close(&f));
}

static fs_result_t remove_entry(fs_node_t *n)
{
    char buf[FS_PATH_MAX], *p = path(n, buf, NULL);
    if (!p)
        return FS_ERR_INVAL;
    FRESULT r = f_unlink(p);
    return r == FR_DENIED && n->type == FS_DIR ? FS_ERR_NOTEMPTY : result(r);
}

static fs_result_t rename_entry(fs_node_t *n, fs_node_t *dir, const char *name)
{
    char old[FS_PATH_MAX], dest[FS_PATH_MAX];
    char *a = path(n, old, NULL), *b = path(dir, dest, name);
    return a && b ? result(f_rename(a, b)) : FS_ERR_INVAL;
}

/* FatFs refuses replacement by rename. Keep both streams named until
 * the swap completes, and restore the original names on failure. */
static fs_result_t swap_files(fs_node_t *dst, fs_node_t *stage)
{
    char a[FS_PATH_MAX], b[FS_PATH_MAX], tmp[FS_PATH_MAX], leaf[32];
    char *old = path(dst, a, NULL), *fresh = path(stage, b, NULL);
    if (!old || !fresh)
        return FS_ERR_INVAL;
    for (unsigned i = 0; i < 32; i++) {
        ksnprintf(leaf, sizeof(leaf), ".swap-%08x", fs_generation() + i);
        char *backup = path(dst->parent, tmp, leaf);
        if (!backup)
            return FS_ERR_NAMETOOLONG;
        FRESULT r = f_rename(old, backup);
        if (r == FR_EXIST)
            continue;
        if (r)
            return result(r);
        r = f_rename(fresh, old);
        if (!r) {
            r = f_rename(backup, fresh);
            if (!r) {
                uint64_t size = dst->size;
                dst->size = stage->size;
                stage->size = size;
                return FS_OK;
            }
            if (f_rename(old, fresh))
                goto failed;
        }
        if (!f_rename(backup, old))
            return result(r);
failed:
        dst->vnode.mount->failed = true;
        return FS_ERR_IO;
    }
    return FS_ERR_EXIST;
}

const filesystem_t exfat_fs = {
    .name = "exfat", .mount = mount_volume, .unmount = unmount_volume, .sync = sync_volume,
    .next = next, .transfer = transfer, .create = create, .remove = remove_entry,
    .rename = rename_entry, .truncate = resize, .swap_contents = swap_files, .fold_case = true
};
