#include "internal.h"
#include <tar.h>

static int octal(const uint8_t *s, unsigned n, unsigned *out)
{
    unsigned i = 0, value = 0;
    while (i < n && s[i] == ' ')
        i++;
    unsigned first = i;
    while (i < n && s[i] >= '0' && s[i] <= '7') {
        if (value > UINT32_MAX / 8)
            return -1;
        value = 8 * value + (s[i++] - '0');
    }
    if (first == i)
        return -1;
    for (; i < n; i++)
        if (s[i] && s[i] != ' ')
            return -1;
    *out = value;
    return 0;
}

static int tar_header(reader_t *r)
{
    const uint8_t *h = r->tar.header;
    unsigned sum = 0, checksum, size;
    for (unsigned i = 0; i < 512; i++)
        sum += h[i];
    if (!sum) {
        r->tar.zeros++;
        return 0;
    }
    if (!r->tar.headers && memcmp(h + 257, "ustar", 5)) {
        r->tar.not_tar = 1;
        return -1;
    }
    r->tar.headers++;
    for (unsigned i = 148; i < 156; i++)
        sum = sum - h[i] + ' ';
    int dir = h[156] == '5';
    if (r->tar.zeros || memcmp(h + 257, "ustar", 5) ||
        (!dir && h[156] && h[156] != '0') ||
        octal(h + 148, 8, &checksum) || sum != checksum || octal(h + 124, 12, &size))
        return -1;
    unsigned n = strnlen((const char *)h + 345, 155);
    if (n) {
        memcpy(r->name, h + 345, n);
        r->name[n++] = '/';
    }
    unsigned leaf = strnlen((const char *)h, 100);
    if (!leaf)
        return -1;
    memcpy(r->name + n, h, leaf);
    r->tar.left = size;
    r->tar.padding = -size & 511;
    return archive_entry(r, n + leaf, size, dir);
}

/* All codecs feed the same 512-byte state machine. */
static int tar_data(void *ctx, const void *data, unsigned bytes)
{
    reader_t *r = ctx;
    const uint8_t *p = data;
    while (bytes) {
        unsigned n = bytes;
        if (r->tar.left) {
            if (n > r->tar.left)
                n = r->tar.left;
            if (r->sink.data(r->sink.ctx, p, n))
                return -1;
            r->tar.left -= n;
        } else if (r->tar.padding) {
            if (n > r->tar.padding)
                n = r->tar.padding;
            r->tar.padding -= n;
        } else {
            if (n > 512 - r->tar.used)
                n = 512 - r->tar.used;
            memcpy(r->tar.header + r->tar.used, p, n);
            r->tar.used += n;
            if (r->tar.used == 512) {
                r->tar.used = 0;
                if (tar_header(r))
                    return -1;
            }
        }
        p += n;
        bytes -= n;
    }
    return 0;
}

static int tar_finish(const reader_t *r, int rc)
{
    if (r->tar.not_tar || (!rc && !r->tar.headers && (r->tar.zeros < 2 || r->tar.used)))
        return TAR_ERR_NOT_TAR;
    if (rc)
        return -1;
    return r->tar.zeros >= 2 && !r->tar.used ? 0 : -1;
}

static uint32_t tar_bound(unsigned max_entries, uint32_t max_payload)
{
    /* Include record padding in the inflation bound, not the payload quota. */
    uint64_t bound = max_payload + (uint64_t)max_entries * 1024 + 10240;
    return bound > UINT32_MAX ? UINT32_MAX : (uint32_t)bound;
}

int tar_read(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink)
{
    reader_t r = {.fd = fd, .sink = sink, .entries = max_entries, .budget = max_payload};
    if (archive_start(&r))
        return -1;
    int rc = archive_decompress((codec_stream_t){&r, archive_pull, tar_data}, archive_detect(fd),
                                tar_bound(max_entries, max_payload));
    return tar_finish(&r, rc);
}

int tar_read_gzip(int fd, unsigned max_entries, uint32_t max_payload, archive_sink_t sink)
{
    reader_t r = {.fd = fd, .sink = sink, .entries = max_entries, .budget = max_payload};
    if (archive_start(&r))
        return -1;
    int rc = deflate_decode((codec_stream_t){&r, archive_pull, tar_data}, DEFLATE_GZIP,
                            tar_bound(max_entries, max_payload));
    return tar_finish(&r, rc);
}

int ciel_tar_read(int fd, unsigned entries, uint32_t limit, archive_sink_t sink)
{
    return tar_read(fd, entries, limit, sink) ? -1 : 0;
}
