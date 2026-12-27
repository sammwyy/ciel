#include <ciel/api.h>
#include <ciel/media.h>
#include <ciel/string.h>
#include <ciel/text.h>

/* No decoder instance or picture-sized allocation is needed while indexing. */
typedef struct {
    int fd;
    unsigned at, end, pos, limit, page, serial;
    uint8_t buf[1024];
    int ogg, continued, rank;
    ciel_audio_tags_t *tags;
    ciel_replaygain_t *gain;
    ciel_picture_fn show;
    void *ctx;
} reader_t;

static unsigned le(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

static unsigned be(const uint8_t *p) { return __builtin_bswap32(le(p)); }

static unsigned syncsafe(const uint8_t *p)
{
    return p[0] << 21 | p[1] << 14 | p[2] << 7 | p[3];
}

static int raw(reader_t *r, uint8_t *p, unsigned n)
{
    while (n) {
        if (r->at == r->end) {
            int got = ciel_read(r->fd, r->buf, sizeof(r->buf));
            if (got <= 0)
                return 0;
            r->at = 0;
            r->end = got;
        }
        unsigned take = r->end - r->at;
        if (take > n)
            take = n;
        if (p) {
            memcpy(p, r->buf + r->at, take);
            p += take;
        }
        r->at += take;
        n -= take;
    }
    return 1;
}

/* Expose one logical packet, excluding page headers and subsequent packets. */
static int page(reader_t *r)
{
    uint8_t h[27], lace[255];
    if (!raw(r, h, 27) || memcmp(h, "OggS\0", 5) || !h[26] ||
        !raw(r, lace, h[26]))
        return 0;
    if (r->ogg && (le(h + 14) != r->serial || (h[5] & 1) != r->continued))
        return 0;
    r->serial = le(h + 14);
    r->page = 0;
    for (unsigned i = 0; i < h[26]; i++) {
        r->page += lace[i];
        r->continued = lace[i] == 255;
        if (!r->continued)
            break;
    }
    return r->page != 0;
}

static int take(reader_t *r, uint8_t *p, unsigned n)
{
    if (n > r->limit - r->pos)
        return 0;
    while (n) {
        unsigned part = n;
        if (r->ogg) {
            if (!r->page && (!r->continued || !page(r)))
                return 0;
            if (part > r->page)
                part = r->page;
            r->page -= part;
        }
        if (!raw(r, p, part))
            return 0;
        r->pos += part;
        if (p)
            p += part;
        n -= part;
    }
    return 1;
}

static int jump(reader_t *r, unsigned at)
{
    if (at > r->limit)
        return 0;
    if (r->ogg)
        return at >= r->pos && take(r, NULL, at - r->pos);
    if (at >= r->pos && at - r->pos <= r->end - r->at)
        r->at += at - r->pos;
    else {
        if (ciel_seek(r->fd, at) < 0)
            return 0;
        r->at = r->end = 0;
    }
    r->pos = at;
    return 1;
}

static void replaygain(reader_t *r, const char *key, unsigned n, unsigned encoding)
{
    if (!r->gain || !n || n > 96)
        return;
    uint8_t data[96];
    if (!take(r, data, n))
        return;
    unsigned wide = encoding == 1 || encoding == 2;
    int big = encoding == 2 || (n >= 2 && data[0] == 0xfe && data[1] == 0xff);
    char value[97];
    unsigned length = 0;
    if (wide && (n & 1))
        return;
    for (unsigned i = 0; i < n; i += 1 + wide) {
        unsigned c = data[i];
        if (wide) {
            c = big ? c << 8 | data[i+1] : c | data[i+1] << 8;
            if (c == 0xfeff)
                continue;
        }
        if (c > 127)
            return;
        value[length++] = c >= 'a' && c <= 'z' ? c - 32 : c;
    }
    value[length] = 0;
    const char *s = value;
    if (!strcmp(key, "TXXX")) {
        unsigned skip = strlen(value) + 1;
        if (skip >= length)
            return;
        key = value;
        s += skip;
    }
    int album = !strcmp(key, "REPLAYGAIN_ALBUM_GAIN") || !strcmp(key, "REPLAYGAIN_ALBUM_PEAK");
    int peak = !strcmp(key, "REPLAYGAIN_TRACK_PEAK") || !strcmp(key, "REPLAYGAIN_ALBUM_PEAK");
    if (!album && !peak && strcmp(key, "REPLAYGAIN_TRACK_GAIN"))
        return;
    while (*s == ' ')
        s++;
    int sign = *s == '-' ? -1 : 1;
    if (*s == '-' || *s == '+')
        s++;
    if (*s < '0' || *s > '9')
        return;
    int gain = 0;
    while (*s >= '0' && *s <= '9') {
        gain = gain * 10 + *s++ - '0';
        if (gain > 99)
            return;
    }
    int unit = peak ? 1000000 : 100;
    gain *= unit;
    if (*s == '.') {
        s++;
        if (*s < '0' || *s > '9')
            return;
        for (int scale = unit / 10; *s >= '0' && *s <= '9'; scale /= 10)
            gain += (*s++ - '0') * scale;
    }
    while (*s == ' ')
        s++;
    if (!peak && !strncmp(s, "DB", 2))
        s += 2;
    while (*s == ' ')
        s++;
    if (*s || (s != value + length && s + 1 != value + length))
        return;
    if (peak) {
        if (sign > 0 && gain && gain <= 32000000) {
            if (album)
                r->gain->album_peak = gain;
            else
                r->gain->track_peak = gain;
        }
    } else {
        r->gain->present |= album ? CIEL_GAIN_ALBUM : CIEL_GAIN_TRACK;
        if (album)
            r->gain->album = sign * gain;
        else
            r->gain->track = sign * gain;
    }
}

static void text(reader_t *r, const char *key, unsigned n, unsigned encoding)
{
    if (!strcmp(key, "TXXX") || !strncmp(key, "REPLAYGAIN_", 11)) {
        replaygain(r, key, n, encoding);
        return;
    }
    ciel_audio_tags_t *t = r->tags;
    char *out;
    unsigned cap;
#define FIELD(a,b,c,field) if (!strcmp(key,a) || !strcmp(key,b) || !strcmp(key,c)) \
    { out = t->field; cap = sizeof(t->field); }
    FIELD("TITLE","TIT2","INAM",title)
    else FIELD("ARTIST","TPE1","IART",artist)
    else FIELD("ALBUM","TALB","IPRD",album)
    else FIELD("GENRE","TCON","IGNR",genre)
    else FIELD("DATE","TDRC","ICRD",date)
    else FIELD("TRACKNUMBER","TRCK","ITRK",track)
    else return;
#undef FIELD
    uint8_t bytes[192];
    if (n > sizeof(bytes))
        n = sizeof(bytes);
    if (!take(r, bytes, n))
        return;
    unsigned written = 0, wide = encoding == 1 || encoding == 2;
    int big = encoding == 2 || (n >= 2 && bytes[0] == 0xfe && bytes[1] == 0xff);
    for (unsigned i = 0; i + wide < n && written + 1 < cap; i += 1 + wide) {
        unsigned ch = bytes[i];
        if (wide) {
            ch = big ? ch << 8 | bytes[i+1] : ch | bytes[i+1] << 8;
            if (ch == 0xfeff)
                continue;
            if (ch >= 0xd800 && ch <= 0xdbff && i + 3 < n) {
                unsigned low = big ? bytes[i+2] << 8 | bytes[i+3] : bytes[i+2] | bytes[i+3] << 8;
                if (low >= 0xdc00 && low <= 0xdfff) {
                    ch = 0x10000 + ((ch - 0xd800) << 10) + low - 0xdc00;
                    i += 2;
                }
            }
        } else if (encoding == 3)
            i += ciel_utf8_decode(bytes + i, n - i, &ch) - 1;
        if (!ch)
            break;
        char encoded[4];
        unsigned size = ciel_utf8_encode(ch < 32 ? ' ' : ch, encoded);
        if (!size || written + size >= cap)
            break;
        memcpy(out + written, encoded, size);
        written += size;
    }
    while (written && out[written-1] == ' ')
        written--;
    out[written] = 0;
}

typedef struct {
    reader_t *r;
    unsigned end, left, bits, value;
    int base64;
} picture_t;

static int picture_read(void *ctx, void *dst, unsigned n)
{
    picture_t *p = ctx;
    if (n > p->left)
        n = p->left;
    p->left -= n;
    if (!p->base64)
        return n <= p->end - p->r->pos && take(p->r, dst, n) ? (int)n : -1;
    for (unsigned i = 0; i < n; i++) {
        while (p->bits < 8) {
            uint8_t c;
            if (p->r->pos >= p->end || !take(p->r, &c, 1))
                return -1;
            int v = c >= 'A' && c <= 'Z' ? c - 'A' :
                    c >= 'a' && c <= 'z' ? c - 'a' + 26 :
                    c >= '0' && c <= '9' ? c - '0' + 52 :
                    c == '+' ? 62 : c == '/' ? 63 : -1;
            if (v < 0)
                return -1;
            p->value = p->value << 6 | v;
            p->bits += 6;
        }
        p->bits -= 8;
        ((uint8_t *)dst)[i] = p->value >> p->bits;
    }
    return n;
}

static void show(picture_t *p, unsigned type)
{
    int rank = type == 3 ? 2 : 1;
    reader_t *r = p->r;
    if (r->show && rank > r->rank && p->left && p->left <= 2 * 1024 * 1024 &&
        !r->show(r->ctx, picture_read, p))
        r->rank = rank;
}

static void picture(reader_t *r, unsigned end, int base64)
{
    if (!r->show || r->rank == 2)
        return;
    picture_t p = {.r=r, .end=end, .left=end-r->pos, .base64=base64};
    uint8_t b[128];
    if (picture_read(&p, b, 4) != 4)
        return;
    unsigned type = be(b);
    for (int i = 0; i < 2; i++) {
        if (picture_read(&p, b, 4) != 4)
            return;
        unsigned n = be(b);
        if (n > 65536)
            return;
        while (n) {
            unsigned part = n > sizeof(b) ? sizeof(b) : n;
            if (picture_read(&p, b, part) != (int)part)
                return;
            n -= part;
        }
    }
    if (picture_read(&p, b, 20) != 20 || be(b + 16) > p.left)
        return;
    p.left = be(b + 16);
    show(&p, type);
}

static void comments(reader_t *r, unsigned end)
{
    uint8_t b[4];
    if (end - r->pos < 8 || !take(r, b, 4) || le(b) > end - r->pos - 4 ||
        !jump(r, r->pos + le(b)) || !take(r, b, 4))
        return;
    unsigned count = le(b);
    for (unsigned i = 0; i < count && i < 512; i++) {
        if (end - r->pos < 4 || !take(r, b, 4) || le(b) > end - r->pos)
            return;
        unsigned next = r->pos + le(b);
        char key[32] = {0};
        for (unsigned k = 0; k < sizeof(key)-1 && r->pos < next; k++) {
            uint8_t c;
            if (!take(r, &c, 1))
                return;
            if (c == '=') {
                if (!strcmp(key, "METADATA_BLOCK_PICTURE"))
                    picture(r, next, 1);
                else
                    text(r, key, next - r->pos, 3);
                break;
            }
            key[k] = c >= 'a' && c <= 'z' ? c - 32 : c;
        }
        if (!jump(r, next))
            return;
    }
}

static void apic(reader_t *r, unsigned end, unsigned encoding)
{
    uint8_t c, type;
    while (r->pos < end && take(r, &c, 1) && c) {}
    if (r->pos >= end || !take(r, &type, 1))
        return;
    while (r->pos < end) {
        uint8_t b[2] = {0};
        unsigned n = encoding == 1 || encoding == 2 ? 2 : 1;
        if (n > end - r->pos || !take(r, b, n))
            return;
        if (!b[0] && !b[1]) {
            picture_t pic = {.r=r, .end=end, .left=end-r->pos};
            show(&pic, type);
            return;
        }
    }
}

static void id3(reader_t *r, uint8_t *h)
{
    unsigned version = h[3], base = r->pos, end = base + syncsafe(h + 6);
    if ((version != 3 && version != 4) || (h[5] & 0x80) || end > r->limit)
        return;
    if (h[5] & 0x40) {
        if (!take(r, h, 4))
            return;
        unsigned extra = version == 4 ? syncsafe(h) : be(h);
        if (extra > end - base || !jump(r, base + (version == 4 ? 0 : 4) + extra))
            return;
    }
    for (int i = 0; i < 512 && r->pos + 10 <= end; i++) {
        if (!take(r, h, 10) || !h[0])
            return;
        unsigned n = version == 4 ? syncsafe(h + 4) : be(h + 4);
        if (!n || n > end - r->pos)
            return;
        unsigned next = r->pos + n;
        uint8_t enc;
        if (!h[9] && take(r, &enc, 1) && enc <= 3) {
            h[4] = 0;
            if (r->show && !memcmp(h, "APIC", 4))
                apic(r, next, enc);
            else if (*h == 'T')
                text(r, (char *)h, n - 1, enc);
        }
        if (!jump(r, next))
            return;
    }
}

static void chunks(reader_t *r, unsigned end, int info)
{
    uint8_t h[16];
    unsigned rate = 0;
    for (int i = 0; i < 512 && end - r->pos >= 8 && take(r, h, 8); i++) {
        unsigned n = le(h + 4);
        if (n > end - r->pos)
            return;
        unsigned next = r->pos + n;
        h[4] = 0;
        if (info)
            text(r, (char *)h, n, 0);
        else if (!memcmp(h, "fmt ", 4) && n >= 16 && take(r, h, 16))
            rate = le(h + 8);
        else if (!memcmp(h, "data", 4) && rate)
            r->tags->seconds = n / rate + (n % rate > (rate - 1) / 2);
        else if (!memcmp(h, "LIST", 4) && n >= 4 && take(r, h, 4) && !memcmp(h, "INFO", 4))
            chunks(r, next, 1);
        else if ((!memcmp(h, "id3 ", 4) || !memcmp(h, "ID3 ", 4)) && n >= 10) {
            if (take(r, h, 10) && !memcmp(h, "ID3", 3) && syncsafe(h+6) <= n-10)
                id3(r, h);
        }
        if (next == end || !jump(r, next + (n & 1)))
            return;
    }
}

int ciel_audio_metadata_replaygain(int fd, ciel_audio_tags_t *tags, ciel_picture_fn fn, void *ctx,
                                   ciel_replaygain_t *gain)
{
    uint64_t length;
    if (gain)
        *gain = (ciel_replaygain_t){0};
    if (!tags || ciel_file_size(fd, &length) || ciel_seek(fd, 0) < 0)
        return -1;
    *tags = (ciel_audio_tags_t){0};
    reader_t r = {.fd=fd, .limit=length > INT32_MAX ? INT32_MAX : (unsigned)length,
                  .tags=tags, .gain=gain, .show=fn, .ctx=ctx};
    uint8_t h[128];
    if (take(&r, h, 10)) {
        if (!memcmp(h, "ID3", 3))
            id3(&r, h);
        else if (!memcmp(h, "fLaC", 4) && jump(&r, 4)) {
            for (int i = 0; i < 512 && take(&r, h, 4); i++) {
                unsigned n = be(h) & 0xffffff;
                if (n > r.limit - r.pos)
                    break;
                unsigned end = r.pos + n;
                if ((h[0] & 127) == 4)
                    comments(&r, end);
                else if ((h[0] & 127) == 6)
                    picture(&r, end, 0);
                if ((h[0] & 128) || !jump(&r, end))
                    break;
            }
        } else if (!memcmp(h, "OggS", 4) && jump(&r, 0) && page(&r)) {
            r.ogg = 1;
            if (r.page == 30 && take(&r, NULL, 30) && page(&r) &&
                take(&r, h, 7) && !memcmp(h, "\3vorbis", 7)) {
                if (r.limit > 3 * 1024 * 1024)
                    r.limit = 3 * 1024 * 1024;
                comments(&r, r.limit);
            }
        } else if (!memcmp(h, "RIFF", 4) && take(&r, h + 10, 2) && !memcmp(h+8, "WAVE", 4))
            chunks(&r, r.limit, 0);
        else if (r.limit >= 128 && jump(&r, r.limit-128) && take(&r, h, 128) && !memcmp(h,"TAG",3)) {
            jump(&r, r.limit-125);
            text(&r, "TITLE", 30, 0);
            text(&r, "ARTIST", 30, 0);
            text(&r, "ALBUM", 30, 0);
            text(&r, "DATE", 4, 0);
        }
    }
    return ciel_seek(fd, 0) < 0 ? -1 : 0;
}

int ciel_audio_metadata_gain(int fd, ciel_audio_tags_t *tags, ciel_picture_fn fn, void *ctx, int *gain)
{
    ciel_replaygain_t levels;
    int result = ciel_audio_metadata_replaygain(fd, tags, fn, ctx, gain ? &levels : NULL);
    if (gain)
        *gain = levels.track;
    return result;
}

int ciel_audio_metadata(int fd, ciel_audio_tags_t *tags, ciel_picture_fn fn, void *ctx)
{
    return ciel_audio_metadata_replaygain(fd, tags, fn, ctx, NULL);
}
