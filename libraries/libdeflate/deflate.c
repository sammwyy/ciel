#include <deflate.h>
#include <stdlib.h>
#include <string.h>

enum { WINDOW = 32768, BLOCK = 4096 };
static const uint16_t lengths[] = {
    3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
};
static const uint16_t distances[] = {
    1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,
    2049,3073,4097,6145,8193,12289,16385,24577
};

static unsigned extra_len(unsigned n) { return n < 8 || n == 28 ? 0 : n / 4 - 1; }
static unsigned extra_dist(unsigned n) { return n < 4 ? 0 : n / 2 - 1; }

uint32_t deflate_crc32(uint32_t previous, const void *data, unsigned size)
{
    static const uint32_t nibble[] = {
        0,0x1db71064,0x3b6e20c8,0x26d930ac,0x76dc4190,0x6b6b51f4,0x4db26158,0x5005713c,
        0xedb88320,0xf00f9344,0xd6d6a3e8,0xcb61b38c,0x9b64c2b0,0x86d3d2d4,0xa00ae278,0xbdbdf21c
    };
    const uint8_t *p = data;
    uint32_t crc = ~previous;
    while (size--) {
        crc ^= *p++;
        crc = (crc >> 4) ^ nibble[crc & 15];
        crc = (crc >> 4) ^ nibble[crc & 15];
    }
    return ~crc;
}

typedef struct {
    codec_stream_t io;
    int format, error;
    unsigned bits, count, pos, end, total, check;
    uint8_t buf[1024];
} stream_t;

static void update(stream_t *s, const uint8_t *p, unsigned n)
{
    if (s->format == DEFLATE_GZIP)
        s->check = deflate_crc32(s->check, p, n);
    else if (s->format == DEFLATE_ZLIB) {
        unsigned a = s->check & 65535, b = s->check >> 16;
        while (n--) {
            a += *p++;
            b += a;
        }
        s->check = (b % 65521 << 16) | (a % 65521);
    }
}

typedef struct {
    uint16_t count[16], symbol[288];
} tree_t;

typedef struct {
    stream_t s;
    tree_t lit, dist;
    unsigned limit, window;
    uint8_t history[WINDOW];
} reader_t;

static unsigned take(stream_t *s, unsigned n)
{
    while (s->count < n) {
        if (s->error)
            return 0;
        if (s->pos == s->end) {
            int got = s->io.read(s->io.ctx, s->buf, sizeof(s->buf));
            if (got <= 0 || (unsigned)got > sizeof(s->buf)) {
                s->error = -1;
                return 0;
            }
            s->pos = 0;
            s->end = got;
        }
        s->bits |= (unsigned)s->buf[s->pos++] << s->count;
        s->count += 8;
    }
    unsigned value = s->bits & ((1u << n) - 1);
    s->bits >>= n;
    s->count -= n;
    return value;
}

static unsigned word(stream_t *s)
{
    unsigned lo = take(s, 16);
    return lo | (take(s, 16) << 16);
}

/* Canonical codes sorted by length, without a large prefix table. */
static int tree(tree_t *t, const uint8_t *width, unsigned n, int codes)
{
    unsigned next[16], sum = 0;
    int left = 1;
    memset(t->count, 0, sizeof(t->count));
    for (unsigned i = 0; i < n; i++)
        t->count[width[i]]++;
    for (unsigned i = 1; i <= 15; i++) {
        left = 2 * left - t->count[i];
        if (left < 0)
            return -1;
        next[i] = sum;
        sum += t->count[i];
    }
    if (left && (codes || sum != t->count[1]))
        return -1;
    for (unsigned i = 0; i < n; i++)
        if (width[i])
            t->symbol[next[width[i]]++] = i;
    return 0;
}

static unsigned symbol(stream_t *s, const tree_t *t)
{
    unsigned index = 0, code = 0;
    for (unsigned i = 1; i <= 15; i++) {
        code = 2 * code + take(s, 1);
        if (code < t->count[i])
            return t->symbol[index + code];
        code -= t->count[i];
        index += t->count[i];
    }
    s->error = -1;
    return 0;
}

static int trees(reader_t *r, unsigned kind)
{
    static const uint8_t order[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
    stream_t *s = &r->s;
    uint8_t widths[320] = {0};
    unsigned nl = 288, nd = 32;
    if (kind == 1) {
        for (unsigned i = 0; i < 320; i++)
            widths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : i < 288 ? 8 : 5;
    } else {
        nl = 257 + take(s, 5);
        nd = 1 + take(s, 5);
        unsigned nc = 4 + take(s, 4);
        if (nl > 286 || nd > 30)
            return -1;
        for (unsigned i = 0; i < nc; i++)
            widths[order[i]] = take(s, 3);
        if (tree(&r->lit, widths, 19, 1))
            return -1;
        for (unsigned i = 0; i < nl + nd;) {
            unsigned v = symbol(s, &r->lit);
            if (s->error || (!i && v == 16))
                return -1;
            unsigned run = v < 16 ? 1 : v == 16 ? 3 + take(s, 2) :
                           v == 17 ? 3 + take(s, 3) : 11 + take(s, 7);
            if (run > nl + nd - i)
                return -1;
            memset(widths + i, v < 16 ? v : v == 16 ? widths[i-1] : 0, run);
            i += run;
        }
    }
    return !widths[256] || tree(&r->lit, widths, nl, 0) || tree(&r->dist, widths + nl, nd, 0);
}

static int emit(reader_t *r, unsigned n)
{
    stream_t *s = &r->s;
    const uint8_t *p = r->history + ((s->total - n) % WINDOW);
    update(s, p, n);
    return s->io.write(s->io.ctx, p, n);
}

static int append(reader_t *r, uint8_t value)
{
    stream_t *s = &r->s;
    if (s->error || s->total == r->limit)
        return -1;
    r->history[s->total++ % WINDOW] = value;
    return !(s->total % BLOCK) && emit(r, BLOCK);
}

static int blocks(reader_t *r)
{
    stream_t *s = &r->s;
    unsigned final;
    do {
        final = take(s, 1);
        unsigned kind = take(s, 2);
        if (s->error || kind == 3)
            return -1;
        if (!kind) {
            s->count = s->bits = 0;
            unsigned n = take(s, 16);
            if ((n ^ take(s, 16)) != 65535)
                return -1;
            while (n--)
                if (append(r, take(s, 8)))
                    return -1;
            continue;
        }
        if (trees(r, kind))
            return -1;
        for (;;) {
            unsigned v = symbol(s, &r->lit);
            if (s->error || v > 285)
                return -1;
            if (v == 256)
                break;
            if (v < 256) {
                if (append(r, v))
                    return -1;
                continue;
            }
            unsigned n = lengths[v - 257] + take(s, extra_len(v - 257));
            v = symbol(s, &r->dist);
            if (v >= 30)
                return -1;
            unsigned dist = distances[v] + take(s, extra_dist(v));
            if (dist > s->total || dist > r->window)
                return -1;
            while (n--)
                if (append(r, r->history[(s->total - dist) % WINDOW]))
                    return -1;
        }
    } while (!final);
    s->count = s->bits = 0;
    return s->total % BLOCK && emit(r, s->total % BLOCK);
}

static unsigned header_byte(stream_t *s)
{
    uint8_t byte = take(s, 8);
    s->check = deflate_crc32(s->check, &byte, 1);
    return byte;
}

static int decode(reader_t *r)
{
    stream_t *s = &r->s;
    r->window = WINDOW;
    if (s->format == DEFLATE_GZIP) {
        if (header_byte(s) != 31 || header_byte(s) != 139 || header_byte(s) != 8)
            return -1;
        unsigned flags = header_byte(s);
        if (flags & 224)
            return -1;
        for (unsigned i = 0; i < 6; i++)
            header_byte(s);
        if (flags & 4) {
            unsigned n = header_byte(s);
            n |= header_byte(s) << 8;
            while (n-- && !s->error)
                header_byte(s);
        }
        for (unsigned f = 8; f <= 16; f *= 2)
            if (flags & f)
                while (header_byte(s)) {}
        if ((flags & 2) && take(s, 16) != (s->check & 65535))
            return -1;
        s->check = 0;
    } else if (s->format == DEFLATE_ZLIB) {
        unsigned cm = take(s, 8);
        unsigned fl = take(s, 8);
        if ((cm & 15) != 8 || cm > 120 || (fl & 32) || (256 * cm + fl) % 31)
            return -1;
        r->window = 256u << (cm >> 4);
        s->check = 1;
    }
    if (blocks(r))
        return -1;
    if (s->format == DEFLATE_GZIP && (word(s) != s->check || word(s) != s->total))
        return -1;
    if (s->format == DEFLATE_ZLIB && word(s) != __builtin_bswap32(s->check))
        return -1;
    return s->error || s->pos != s->end || s->io.read(s->io.ctx, s->buf, 1) != 0 ? -1 : 0;
}

int deflate_decode(codec_stream_t filter, int format, uint32_t limit)
{
    if (!filter.read || !filter.write || (unsigned)format > DEFLATE_GZIP)
        return -1;
    reader_t *r = calloc(1, sizeof(*r));
    if (!r)
        return -1;
    r->s.io = filter;
    r->s.format = format;
    r->limit = limit;
    int result = decode(r);
    free(r);
    return result;
}

static void put(stream_t *s, unsigned value, unsigned n)
{
    s->bits |= value << s->count;
    s->count += n;
    while (s->count >= 8) {
        s->buf[s->pos++] = s->bits;
        s->bits >>= 8;
        s->count -= 8;
        if (s->pos == sizeof(s->buf)) {
            if (!s->error && s->io.write(s->io.ctx, s->buf, s->pos))
                s->error = -1;
            s->pos = 0;
        }
    }
}

static void code(stream_t *s, unsigned value, unsigned n)
{
    unsigned reversed = 0;
    for (unsigned i = 0; i < n; i++, value >>= 1)
        reversed = reversed * 2 + (value & 1);
    put(s, reversed, n);
}

static void fixed(stream_t *s, unsigned v)
{
    if (v < 144) code(s, v + 48, 8);
    else if (v < 256) code(s, v + 256, 9);
    else if (v < 280) code(s, v - 256, 7);
    else code(s, v - 88, 8);
}

/* One previous match per hash. Bound both work and history to one block. */
static void encode(stream_t *s, uint8_t *p, unsigned size, uint16_t *hash)
{
    memset(hash, 0, 1024 * sizeof(*hash));
    put(s, 2, 3);
    for (unsigned i = 0; i < size;) {
        unsigned n = 0, distance = 0;
        if (i + 2 < size) {
            unsigned h = (p[i] * 961 + p[i+1] * 31 + p[i+2]) & 1023;
            unsigned prev = hash[h];
            hash[h] = i + 1;
            if (prev) {
                distance = i + 1 - prev;
                while (n < 258 && i + n < size && p[i+n] == p[i+n-distance])
                    n++;
            }
        }
        if (n < 3) {
            fixed(s, p[i++]);
            continue;
        }
        unsigned l = 0, d = 0;
        while (l < 28 && n >= lengths[l+1]) l++;
        while (distance >= distances[d+1]) d++;
        fixed(s, 257 + l);
        put(s, n - lengths[l], extra_len(l));
        code(s, d, 5);
        put(s, distance - distances[d], extra_dist(d));
        i += n;
    }
    fixed(s, 256);
}

int deflate_encode(codec_stream_t filter, int format)
{
    if (!filter.read || !filter.write || (unsigned)format > DEFLATE_GZIP)
        return -1;
    stream_t s = {.io = filter, .format = format, .check = format == DEFLATE_ZLIB};
    uint16_t *hash = malloc(2048 + BLOCK);
    if (!hash)
        return -1;
    uint8_t *p = (uint8_t *)(hash + 1024);
    if (format == DEFLATE_GZIP) {
        memcpy(s.buf, "\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
        s.pos = 10;
    } else if (format == DEFLATE_ZLIB)
        put(&s, 0x0178, 16);
    while (!s.error) {
        int n = filter.read(filter.ctx, p, BLOCK);
        if ((unsigned)n > BLOCK) {
            s.error = -1;
            break;
        }
        if (!n)
            break;
        s.total += n;
        update(&s, p, n);
        encode(&s, p, n, hash);
    }
    free(hash);
    put(&s, 3, 3);
    fixed(&s, 256);
    put(&s, 0, (8 - s.count) & 7);
    if (format != DEFLATE_RAW) {
        unsigned sum = format == DEFLATE_ZLIB ? __builtin_bswap32(s.check) : s.check;
        put(&s, sum & 65535, 16);
        put(&s, sum >> 16, 16);
        if (format == DEFLATE_GZIP) {
            put(&s, s.total & 65535, 16);
            put(&s, s.total >> 16, 16);
        }
    }
    return s.error || (s.pos && filter.write(filter.ctx, s.buf, s.pos)) ? -1 : 0;
}
