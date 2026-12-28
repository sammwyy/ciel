#include "zip_internal.h"
#include <lzma.h>

int zip_aes_init(zip_aes_t *s, const char *password, uint8_t header[18], int writing)
{
    uint8_t key[66];
    if (writing && ciel_random_bytes(header, 16))
        return ZIP_ERR_ENTROPY;
    int rc = pbkdf2_sha1(password, strlen(password), header, 16, 1000, key, sizeof(key));
    if (!rc) {
        if (writing)
            memcpy(header + 16, key + 64, 2);
        else if (!ciel_crypto_equal(header + 16, key + 64, 2))
            rc = ZIP_ERR_BAD_PASSWORD;
        if (!rc) {
            aes256_ctr_init(&s->ctr, key, (const uint8_t[16]){1}, 1);
            hmac_sha1_init(&s->mac, key + 32, 32);
        }
    }
    ciel_secret_clear(key, sizeof(key));
    return rc;
}

int zip_version(int method)
{
    switch (method) {
    case ZIP_STORE: case ZIP_DEFLATE: return 20;
    case ZIP_BZIP2: return 46;
    case ZIP_LZMA: case ZIP_ZSTD: return 63;
    default: return 0;
    }
}

/* APPNOTE 5.8: ZIP prefixes the five LZMA properties with version and
 * length instead of following them with the eight-byte Alone size. */
typedef struct {
    codec_stream_t io;
    uint8_t header[13];
    unsigned pos;
    int writing;
} prefix_t;

static int pull(void *ctx, void *dst, unsigned n)
{
    prefix_t *p = ctx;
    if (!p->writing && p->pos < 13) {
        if (n > 13 - p->pos)
            n = 13 - p->pos;
        memcpy(dst, p->header + p->pos, n);
        p->pos += n;
        return n;
    }
    return p->io.read(p->io.ctx, dst, n);
}

static int push(void *ctx, const void *src, unsigned n)
{
    prefix_t *p = ctx;
    const uint8_t *data = src;
    if (p->writing && p->pos < 13) {
        unsigned take = n < 13 - p->pos ? n : 13 - p->pos;
        memcpy(p->header + p->pos, data, take);
        data += take;
        n -= take;
        p->pos += take;
        if (p->pos == 13) {
            uint8_t h[9] = {9, 4, 5, 0};
            memcpy(h + 4, p->header, 5);
            if (p->io.write(p->io.ctx, h, sizeof(h)))
                return -1;
        }
    }
    return n ? p->io.write(p->io.ctx, data, n) : 0;
}

int zip_codec(codec_stream_t io, int method, int writing, uint32_t size, int eos)
{
    if (method == ZIP_DEFLATE)
        return writing ? deflate_encode(io, DEFLATE_RAW) : deflate_decode(io, DEFLATE_RAW, size);
    if (method == ZIP_LZMA) {
        prefix_t p = {.io = io, .writing = writing};
        codec_stream_t stream = {&p, pull, push};
        if (writing)
            return lzma_compress(stream);
        uint8_t h[9];
        if (io.read(io.ctx, h, 9) != 9 || h[2] != 5 || h[3])
            return -1;
        memcpy(p.header, h + 4, 5);
        uint64_t length = eos ? UINT64_MAX : size;
        for (int i = 0; i < 8; i++)
            p.header[5 + i] = length >> (8 * i);
        return lzma_decompress(stream, size, 0);
    }
    int comp = method == ZIP_STORE ? ARCHIVE_NONE : method == ZIP_BZIP2 ? ARCHIVE_BZIP2 :
               method == ZIP_ZSTD ? ARCHIVE_ZSTD : -1;
    return writing ? archive_compress(io, comp) : archive_decompress(io, comp, size);
}
