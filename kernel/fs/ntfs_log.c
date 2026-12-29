/* Managed data volumes only. The root's named $Ciel stream holds one
 * redo transaction. Never interpret or overwrite Windows $LogFile. */
#include "ntfs.h"
#include <ciel/fs/fat.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

enum { PAGE = 4096, LOG = 2000, PAGES = 16, MFT = 4, MIRROR = 8191, FLAGS = 3072 + 442 };

struct ntfs_log {
    unsigned count;
    uint32_t target[PAGES];
    uint8_t *page[PAGES];
    bool pending;
};

static uint32_t checksum(const uint8_t *p, unsigned len)
{
    uint32_t crc = ~0u;
    while (len--) {
        crc ^= *p++;
        for (unsigned i = 0; i < 8; i++)
            crc = (crc >> 1) ^ (0xedb88320u & -(crc & 1));
    }
    return ~crc;
}

static void reset(ntfs_log_t *log)
{
    while (log->count)
        kfree(log->page[--log->count]);
    log->pending = false;
}

void ntfs_end(mount_t *m)
{
    ntfs_t *v = m->data;
    if (v->log)
        reset(v->log);
    kfree(v->log);
    v->log = NULL;
}

static uint8_t *find(ntfs_log_t *log, uint32_t lcn)
{
    for (unsigned i = 0; i < log->count; i++)
        if (log->target[i] == lcn)
            return log->page[i];
    return NULL;
}

bool ntfs_bytes(mount_t *m, uint64_t pos, void *out, size_t len)
{
    ntfs_t *v = m->data;
    if (!v->log || !v->log->count)
        return block_bytes(m->device, pos, out, len);
    while (len) {
        unsigned off = pos % PAGE, n = len < PAGE - off ? len : PAGE - off;
        uint8_t *p = find(v->log, pos / PAGE);
        if (p)
            memcpy(out, p + off, n);
        else if (!block_bytes(m->device, pos, out, n))
            return false;
        out = (uint8_t *)out + n;
        pos += n;
        len -= n;
    }
    return true;
}

static bool allowed(ntfs_t *v, uint32_t lcn)
{
    return lcn == 2 || (lcn >= 20 && lcn < MFT + v->records / 4) || lcn == 2053 ||
           (lcn >= v->bitmap && lcn - v->bitmap < (v->clusters + 32767) / 32768) ||
           (lcn >= v->first_data && lcn < v->clusters);
}

fs_result_t ntfs_page(mount_t *m, uint32_t lcn, uint8_t **buf)
{
    ntfs_t *v = m->data;
    ntfs_log_t *log = v->log;
    if (!log || log->pending || m->failed || !allowed(v, lcn))
        return FS_ERR_ROFS;
    *buf = find(log, lcn);
    if (*buf)
        return FS_OK;
    if (log->count == PAGES)
        return FS_ERR_NOSPACE;
    *buf = kmalloc(PAGE);
    if (!*buf)
        return FS_ERR_NOMEM;
    log->target[log->count] = lcn;
    log->page[log->count++] = *buf;
    return block_bytes(m->device, (uint64_t)lcn * PAGE, *buf, PAGE) ? FS_OK : FS_ERR_IO;
}

static bool dirty(mount_t *m, uint8_t flag)
{
    return block_store(m->device, MFT * PAGE + FLAGS, &flag, 1) &&
           block_store(m->device, MIRROR * PAGE + FLAGS, &flag, 1) && block_flush(m->device);
}

static fs_result_t checkpoint(mount_t *m)
{
    ntfs_t *v = m->data;
    ntfs_log_t *log = v->log;
    if (!log)
        return FS_ERR_ROFS;
    if (!log->pending)
        return FS_OK;
    uint8_t zero[512] = {0};
    if (!dirty(m, 1))
        goto fail;
    for (unsigned i = 0; i < log->count; i++)
        if (!block_store(m->device, (uint64_t)log->target[i] * PAGE, log->page[i], PAGE))
            goto fail;
    if (!block_flush(m->device) || !dirty(m, 0) ||
        !block_store(m->device, LOG * PAGE, zero, sizeof(zero)) || !block_flush(m->device))
        goto fail;
    reset(log);
    return FS_OK;
fail:
    m->failed = true;
    return FS_ERR_IO;
}

fs_result_t ntfs_commit(mount_t *m, fs_result_t status)
{
    ntfs_t *v = m->data;
    ntfs_log_t *log = v->log;
    if (!log || !m->writable || m->failed || log->pending)
        return FS_ERR_ROFS;
    if (status || !log->count) {
        reset(log);
        return status;
    }
    uint8_t header[512] = "CIELREDO";
    put32(header + 8, m->serial);
    put32(header + 12, log->count);
    for (unsigned i = 0; i < log->count; i++) {
        put32(header + 16 + i*8, log->target[i]);
        put32(header + 20 + i*8, checksum(log->page[i], PAGE));
        if (!block_store(m->device, (LOG + 1 + i) * PAGE, log->page[i], PAGE))
            goto fail;
    }
    put32(header + 508, checksum(header, 508));
    if (!block_flush(m->device) || !block_store(m->device, LOG * PAGE, header, 512) ||
        !block_flush(m->device))
        goto fail;
    log->pending = true;
    return checkpoint(m);
fail:
    m->failed = true;
    reset(log);
    return FS_ERR_IO;
}

static fs_result_t replay(mount_t *m, bool unclean)
{
    ntfs_t *v = m->data;
    uint8_t header[512];
    if (!block_bytes(m->device, LOG * PAGE, header, sizeof(header)))
        return FS_ERR_IO;
    if (!memcmp(header, (uint8_t[512]){0}, 512))
        return unclean ? FS_ERR_CORRUPT : FS_OK;
    unsigned count = get32(header + 12);
    if (memcmp(header, "CIELREDO", 8) || get32(header + 8) != m->serial || !count ||
        count > PAGES || checksum(header, 508) != get32(header + 508))
        return FS_ERR_CORRUPT;
    for (unsigned i = 0; i < count; i++) {
        uint32_t lcn = get32(header + 16 + i*8);
        uint8_t *p;
        if (find(v->log, lcn) || ntfs_page(m, lcn, &p) ||
            !block_bytes(m->device, (LOG + 1 + i) * PAGE, p, PAGE) ||
            checksum(p, PAGE) != get32(header + 20 + i*8))
            return FS_ERR_CORRUPT;
    }
    v->log->pending = true;
    return FS_OK;
}

/* Reject changed geometry, moved system streams or Windows log activity.
 * A boot signature by itself is never a grant to write. */
static bool layout(mount_t *m, const uint8_t *boot)
{
    ntfs_t *v = m->data;
    uint8_t *r = v->record, *p = v->index;
    bool legacy = boot[106] == '1';
    if (v->cluster != PAGE || v->clusters < 16383 || v->clusters > INT32_MAX ||
        (legacy && v->clusters >= 4194304))
        return false;
    unsigned pages = (v->clusters + 32767) / 32768;
    v->records = legacy ? 256 : 4096;
    v->bitmap = pages <= MIRROR - 2153 ? 2153 : 8704;
    v->first_data = v->bitmap == 8704 ? 8704 + pages : 8704;
    if (v->clusters * 8 + 8 != m->device->sector_count || get32(boot + 48) != MFT ||
        get32(boot + 56) != MIRROR || get32(boot + 52) || get32(boot + 60) ||
        get32(v->mft + 304) != v->records * 1024 || get32(v->mft + 376) != v->records / 8 ||
        get32(v->mft + 320) != (legacy ? 0x44011 : 0x04040012) ||
        get32(v->mft + 392) != 0x020111 || get16(r + 16) != 5 || get32(r + 24) != 600 ||
        get32(r + 296) != 0x80 || get32(r + 300) != 88 || get32(r + 336) != 17*PAGE ||
        memcmp(r + 360, "$\0C\0i\0e\0l\0", 10) ||
        get32(r + 376) != 0x07d01121 || get32(r + 544) != 0x08050121 ||
        get32(r + 584) != 1)
        return false;
    if (!block_bytes(m->device, MFT*PAGE + 6*1024, r, 1024) ||
        !ntfs_fixup(r, 1024, "FILE") ||
        (legacy ? (r[320] != 0x21 || get16(r + 322) != 2153 || r[321] != pages || r[324]) :
         (r[320] != 0x23 || (get32(r + 321) & 0xffffff) != pages ||
          get16(r + 324) != v->bitmap || r[326])))
        return false;
    if (!block_bytes(m->device, MFT*PAGE + 3*1024, r, 1024) ||
        !ntfs_fixup(r, 1024, "FILE") || get32(r + 408) != 0x70 || get16(r + 428) != 24 ||
        get16(r + 440) != 0x103 || !block_bytes(m->device, 8192 * PAGE, p, PAGE))
        return false;
    for (unsigned i = 0; i < PAGE; i++)
        if (p[i] != 255)
            return false;
    return true;
}

fs_result_t ntfs_enable(mount_t *m)
{
    ntfs_t *v = m->data;
    if (!v->log)
        return FS_ERR_ROFS;
    fs_result_t r = ntfs_validate(m);
    return r ?: checkpoint(m);
}

fs_result_t ntfs_managed(mount_t *m, const uint8_t *boot, bool unclean)
{
    ntfs_t *v = m->data;
    if (!layout(m, boot))
        return unclean ? FS_ERR_CORRUPT : m->writable ? FS_ERR_ROFS : FS_OK;
    v->log = kcalloc(1, sizeof(*v->log));
    if (!v->log)
        return FS_ERR_NOMEM;
    fs_result_t r = replay(m, unclean);
    if (r)
        return r;
    m->root->readonly = false;
    return m->writable ? ntfs_enable(m) : FS_OK;
}
