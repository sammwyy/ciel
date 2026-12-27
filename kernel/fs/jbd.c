/* JBD2 v2 classic tags, one synchronous transaction at a time. Journal
 * file data too: no home block changes before the commit is durable.
 * No wrapping, revokes, checksummed tags or external journal devices. */
#include "jbd.h"
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

enum { SIZE = 4096, LIMIT = 32, MAGIC = 0xc03b3998, DESC = 1, COMMIT = 2, SUPER = 4,
       ESCAPE = 1, SAME = 2, LAST = 8, RECOVER = 4 };

struct journal {
    mount_t *m;
    uint32_t first, length, blocks, seq, feature;
    unsigned count;
    bool replay;
    fs_result_t error;
    struct {
        uint32_t home;
        uint8_t *data;
    } page[LIMIT];
    uint32_t scratch[SIZE / 4];
};

static uint32_t be(uint32_t n) { return __builtin_bswap32(n); }

static bool read_log(journal_t *j, unsigned block, void *buf)
{
    return block < j->length &&
           block_bytes(j->m->device, (uint64_t)(j->first + block) * SIZE, buf, SIZE);
}

static bool write_block(journal_t *j, unsigned block, const void *data)
{
    return block_store(j->m->device, (uint64_t)block * SIZE, data, SIZE);
}

static void discard(journal_t *j)
{
    while (j->count)
        kfree(j->page[--j->count].data);
    j->error = FS_OK;
}

void jbd_close(journal_t *j)
{
    if (j)
        discard(j);
    kfree(j);
}

static uint8_t *page(journal_t *j, uint32_t block, bool allocate)
{
    for (unsigned i = 0; i < j->count; i++)
        if (j->page[i].home == block)
            return j->page[i].data;
    if (!allocate)
        return NULL;
    if (block >= j->blocks || (block >= j->first && block - j->first < j->length)) {
        j->error = FS_ERR_CORRUPT;
        return NULL;
    }
    if (j->count >= LIMIT) {
        j->error = FS_ERR_NOSPACE;
        return NULL;
    }
    uint8_t *buf = kmalloc(SIZE);
    if (!buf) {
        j->error = FS_ERR_NOMEM;
        return NULL;
    }
    if (!block_bytes(j->m->device, (uint64_t)block * SIZE, buf, SIZE)) {
        kfree(buf);
        j->error = FS_ERR_IO;
        return NULL;
    }
    j->page[j->count].home = block;
    j->page[j->count++].data = buf;
    return buf;
}

bool jbd_read(journal_t *j, uint64_t pos, void *data, unsigned len)
{
    while (len) {
        unsigned off = pos % SIZE, n = len < SIZE - off ? len : SIZE - off;
        uint8_t *buf = page(j, pos / SIZE, false);
        if (buf)
            memcpy(data, buf + off, n);
        else if (!block_bytes(j->m->device, pos, data, n))
            return false;
        data = (uint8_t *)data + n;
        pos += n;
        len -= n;
    }
    return true;
}

fs_result_t jbd_stage(journal_t *j, uint64_t pos, const void *data, unsigned len)
{
    if (j->replay || pos + len > (uint64_t)j->blocks * SIZE)
        return FS_ERR_ROFS;
    while (len) {
        unsigned off = pos % SIZE, n = len < SIZE - off ? len : SIZE - off;
        uint8_t *buf = page(j, pos / SIZE, true);
        if (!buf)
            return j->error;
        memcpy(buf + off, data, n);
        data = (const uint8_t *)data + n;
        pos += n;
        len -= n;
    }
    return FS_OK;
}

static bool header(const journal_t *j, uint32_t kind)
{
    return j->scratch[0] == be(MAGIC) && j->scratch[1] == be(kind) &&
           j->scratch[2] == be(j->seq);
}

static bool set_start(journal_t *j, unsigned start)
{
    uint32_t p[] = {be(j->seq), be(start)};
    return block_store(j->m->device, (uint64_t)j->first * SIZE + 24, p, sizeof(p)) &&
           block_flush(j->m->device);
}

static bool set_recovery(journal_t *j, bool value)
{
    uint32_t flags = j->feature | (value ? RECOVER : 0);
    return block_store(j->m->device, 1024 + 96, &flags, 4) && block_flush(j->m->device);
}

fs_result_t jbd_checkpoint(journal_t *j)
{
    if (!j || !j->replay)
        return FS_OK;
    for (unsigned i = 0; i < j->count; i++)
        if (!write_block(j, j->page[i].home, j->page[i].data))
            goto fail;
    j->seq++;
    if (!block_flush(j->m->device) || !set_start(j, 0) || !set_recovery(j, false))
        goto fail;
    j->replay = false;
    discard(j);
    return FS_OK;
fail:
    j->m->failed = true;
    return FS_ERR_IO;
}

fs_result_t jbd_open(mount_t *m, journal_t **out, uint32_t blocks, uint32_t first,
                     uint32_t length, bool recovery)
{
    if (length < 1024 || first < 2 || first >= blocks || length > blocks - first)
        return FS_ERR_CORRUPT;
    journal_t *j = kcalloc(1, sizeof(*j));
    if (!j)
        return FS_ERR_NOMEM;
    *out = j;
    j->m = m;
    j->first = first;
    j->length = length;
    j->blocks = blocks;
    uint32_t *p = j->scratch;
    if (!read_log(j, 0, p) || !block_bytes(m->device, 1024 + 96, &j->feature, 4))
        return FS_ERR_IO;
    j->feature &= ~RECOVER;
    if (p[0] != be(MAGIC) || p[1] != be(SUPER) || p[3] != be(SIZE) ||
        p[4] != be(length) || p[5] != be(1) || p[8] || p[9] || p[10] || p[11] ||
        memcmp(p + 12, m->uuid, 16) || p[16] != be(1))
        return FS_ERR_UNSUPPORTED;
    j->seq = be(p[6]);
    j->replay = recovery;
    if (!p[7])
        return FS_OK;
    if (!recovery || p[7] != be(1))
        return FS_ERR_UNSUPPORTED;
    if (!read_log(j, 1, p))
        return FS_ERR_IO;
    if (!header(j, DESC) || memcmp(p + 5, m->uuid, 16))
        return FS_ERR_CORRUPT;
    unsigned at = 3;
    for (;;) {
        uint32_t home = be(p[at]), flags = be(p[at + 1]);
        if ((flags & ~(LAST | SAME | ESCAPE)) || !!(flags & SAME) != (at != 3) ||
            page(j, home, false))
            return FS_ERR_CORRUPT;
        uint8_t *buf = page(j, home, true);
        if (!buf)
            return j->error;
        if (!read_log(j, 1 + j->count, buf))
            return FS_ERR_IO;
        if (flags & ESCAPE)
            *(uint32_t *)buf = be(MAGIC);
        if (flags & LAST)
            break;
        at += at == 3 ? 6 : 2;
    }
    if (!read_log(j, 2 + j->count, p))
        return FS_ERR_IO;
    if (!header(j, COMMIT)) {
        if (p[0] || p[1] || p[2])
            return FS_ERR_UNSUPPORTED;
        discard(j);
    } else {
        j->seq++;
        if (!read_log(j, 3 + j->count, p) || header(j, DESC))
            return FS_ERR_UNSUPPORTED;
        j->seq--;
    }
    return FS_OK;
}

fs_result_t jbd_finish(journal_t *j, fs_result_t status)
{
    if (!j)
        return status;
    if (status || j->error || !j->count) {
        status = status ?: j->error;
        discard(j);
        return status;
    }
    uint32_t *p = j->scratch;
    memset(p, 0, SIZE);
    p[0] = be(MAGIC);
    p[1] = be(DESC);
    p[2] = be(j->seq);
    memcpy(p + 5, j->m->uuid, 16);
    unsigned at = 3;
    for (unsigned i = 0; i < j->count; i++) {
        uint32_t *data = (uint32_t *)j->page[i].data;
        unsigned flags = (i ? SAME : 0) | (i + 1 == j->count ? LAST : 0);
        /* A checkpoint which includes the superblock must preserve
         * NEEDS_RECOVERY until all other home blocks are durable. */
        if (!j->page[i].home)
            data[(1024 + 96) / 4] |= RECOVER;
        if (*data == be(MAGIC)) {
            flags |= ESCAPE;
            *data = 0;
        }
        if (!write_block(j, j->first + 2 + i, data))
            goto fail;
        if (flags & ESCAPE)
            *data = be(MAGIC);
        p[at] = be(j->page[i].home);
        p[at + 1] = be(flags);
        at += i ? 2 : 6;
    }
    if (!write_block(j, j->first + 1, p))
        goto fail;
    memset(p, 0, SIZE);
    unsigned commit = j->first + 2 + j->count;
    if (!write_block(j, commit, p) || !write_block(j, commit + 1, p) ||
        !block_flush(j->m->device) || !set_recovery(j, true) || !set_start(j, 1))
        goto fail;
    p[0] = be(MAGIC);
    p[1] = be(COMMIT);
    p[2] = be(j->seq);
    if (!write_block(j, commit, p) || !block_flush(j->m->device))
        goto fail;
    j->replay = true;
    return jbd_checkpoint(j);
fail:
    j->m->failed = true;
    return FS_ERR_IO;
}
