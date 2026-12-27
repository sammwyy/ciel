#include <bearssl.h>
#include <stdbool.h>
#include <ciel/api.h>
#include <ciel/string.h>
#include <ciel/tls_client.h>
#include "anchors.h"

struct ciel_tls {
    br_ssl_client_context client;
    br_x509_minimal_context validator;
    br_sslio_context io;
    unsigned char records[BR_SSL_BUFSIZE_MONO];
    char input[CIEL_NET_BLOCK];
    unsigned at, end;
    br_x509_decoder_context decoder;
    br_x509_trust_anchor anchor;
    unsigned char subject[1024];
};

_Static_assert(sizeof(ciel_tls_t) <= CIEL_SHARED_MAX, "TLS workspace exceeds one mapping");

static int receive(void *ctx, unsigned char *out, size_t size)
{
    ciel_tls_t *t = ctx;
    if (t->at == t->end) {
        int n = ciel_network(CIEL_NET_READ, "tcp", "/", t->input);
        if (n <= 0)
            return -1; /* TCP EOF is not a TLS close_notify. */
        t->at = 0;
        t->end = n;
    }
    if (size > t->end - t->at)
        size = t->end - t->at;
    memcpy(out, t->input + t->at, size);
    t->at += size;
    return size;
}

static int transmit(void *ctx, const unsigned char *data, size_t size)
{
    (void)ctx;
    return ciel_tcp_send(data, size);
}

static void subject(void *ctx, const void *bytes, size_t n)
{
    ciel_tls_t *t = ctx;
    size_t len = t->anchor.dn.len;
    if (len > sizeof(t->subject) || n > sizeof(t->subject) - len) {
        t->anchor.dn.len = sizeof(t->subject) + 1;
        return;
    }
    memcpy(t->subject + len, bytes, n);
    t->anchor.dn.len += n;
}

static void certificate(void *ctx, const void *bytes, size_t n)
{
    br_x509_decoder_push(ctx, bytes, n);
}

static bool load_ca(ciel_tls_t *t, int fd)
{
    br_pem_decoder_context pem;
    br_pem_decoder_init(&pem);
    br_x509_decoder_init(&t->decoder, subject, t);
    int n;
    while ((n = ciel_read(fd, t->input, sizeof(t->input))) > 0) {
        for (int pos = 0; pos < n;) {
            size_t used = br_pem_decoder_push(&pem, t->input + pos, n - pos);
            if (!used)
                return false;
            pos += used;
            switch (br_pem_decoder_event(&pem)) {
            case BR_PEM_BEGIN_OBJ:
                if (strcmp(br_pem_decoder_name(&pem), "CERTIFICATE"))
                    return false;
                br_pem_decoder_setdest(&pem, certificate, &t->decoder);
                break;
            case BR_PEM_END_OBJ: {
                br_x509_pkey *key = br_x509_decoder_get_pkey(&t->decoder);
                if (!key || !br_x509_decoder_isCA(&t->decoder) ||
                    !t->anchor.dn.len || t->anchor.dn.len > sizeof(t->subject))
                    return false;
                t->anchor.dn.data = t->subject;
                t->anchor.flags = BR_X509_TA_CA;
                t->anchor.pkey = *key;
                return true;
            }
            case BR_PEM_ERROR:
                return false;
            }
        }
    }
    return false;
}

static bool dns_name(const char *s)
{
    /* BearSSL minimal matches dNSName, not iPAddress SANs. */
    unsigned label = 0;
    bool alpha = false;
    for (; *s; s++) {
        if (*s == '.') {
            if (!label || s[-1] == '-')
                return false;
            label = 0;
            continue;
        }
        if ((*s | 32) >= 'a' && (*s | 32) <= 'z')
            alpha = true;
        else if ((*s < '0' || *s > '9') && (!label || *s != '-'))
            return false;
        if (++label > 63)
            return false;
    }
    return alpha && label && s[-1] != '-';
}

enum { BAD_CA = -100, BAD_TIME, BAD_NAME, NO_ENTROPY, BAD_CERT, HANDSHAKE };

const char *ciel_tls_error(int status)
{
    switch (status) {
    case BAD_CA: return "Cannot read PEM trust anchor";
    case BAD_TIME: return "TLS requires a valid UTC clock";
    case BAD_NAME: return "TLS requires a DNS hostname";
    case NO_ENTROPY: return "TLS needs a secure random source (VirtIO-RNG or RDRAND)";
    case BAD_CERT: return "TLS certificate verification failed";
    case HANDSHAKE: return "TLS handshake failed";
    default: return ciel_strerror(status);
    }
}

void ciel_tls_close(ciel_tls_t *t)
{
    if (t) {
        ciel_network(CIEL_NET_CLOSE, "tcp", "/", t->input);
        memset(t, 0, sizeof(*t));
        ciel_shared_unmap(t);
    }
}

int ciel_tls_open(ciel_tls_t **out, const char *name, const char *endpoint, const char *ca)
{
    static const uint16_t suites[] = {
        BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
        BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384,
        BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384
    };
    if (!out || !name || !endpoint)
        return CIEL_ERR_INVALID;
    *out = NULL;
    if (!dns_name(name))
        return BAD_NAME;
    uint64_t now;
    if (ciel_wall_time(&now))
        return BAD_TIME;
    int fd = ciel_shared_create(sizeof(ciel_tls_t));
    if (fd < 0)
        return fd;
    ciel_tls_t *t = ciel_shared_map(fd, CIEL_MAP_READ | CIEL_MAP_WRITE);
    ciel_close(fd);
    if (!t)
        return CIEL_ERR_NO_MEMORY;
    if (ca) {
        fd = ciel_open(ca);
        bool ok = fd >= 0 && load_ca(t, fd);
        if (fd >= 0)
            ciel_close(fd);
        if (!ok) {
            ciel_shared_unmap(t);
            return BAD_CA;
        }
    }
    br_ssl_client_init_full(&t->client, &t->validator, ca ? &t->anchor : TAs, ca ? 1 : TAs_NUM);
    br_ssl_engine_context *engine = &t->client.eng;
    br_ssl_engine_set_versions(engine, BR_TLS12, BR_TLS12);
    br_ssl_engine_set_suites(engine, suites, sizeof(suites) / sizeof(*suites));
    br_x509_minimal_set_hash(&t->validator, br_sha1_ID, NULL);
    br_ssl_engine_add_flags(engine, BR_OPT_NO_RENEGOTIATION);
    br_x509_minimal_set_time(&t->validator, 719528 + now / 86400, now % 86400);
    br_ssl_engine_set_buffer(engine, t->records, sizeof(t->records), 0);
    /* BearSSL also attempts its hardware seeder on reset. Do not mark
     * the DRBG seeded unless the device delivered all 32 bytes. */
    uint8_t seed[32];
    if (!ciel_device_entropy(seed)) {
        br_ssl_engine_inject_entropy(engine, seed, sizeof(seed));
        memset(seed, 0, sizeof(seed));
    }
    if (!br_ssl_client_reset(&t->client, name, 0)) {
        int error = br_ssl_engine_last_error(engine);
        ciel_shared_unmap(t);
        return error == BR_ERR_NO_RANDOM ? NO_ENTROPY : HANDSHAKE;
    }
    int r = ciel_tcp_connect(endpoint);
    if (r) {
        ciel_shared_unmap(t);
        return r;
    }
    br_sslio_init(&t->io, engine, receive, t, transmit, t);
    if (br_sslio_flush(&t->io)) {
        int error = br_ssl_engine_last_error(engine);
        ciel_tls_close(t);
        return error >= BR_ERR_X509_INVALID_VALUE && error <= BR_ERR_X509_NOT_TRUSTED ?
               BAD_CERT : HANDSHAKE;
    }
    *out = t;
    return 0;
}

int ciel_tls_write(ciel_tls_t *t, const void *data, unsigned n)
{
    return br_sslio_write_all(&t->io, data, n) || br_sslio_flush(&t->io) ? CIEL_ERR_IO : 0;
}

int ciel_tls_read(ciel_tls_t *t, void *data, unsigned n)
{
    int count = br_sslio_read(&t->io, data, n);
    if (count >= 0)
        return count;
    return br_ssl_engine_last_error(&t->client.eng) == BR_ERR_OK ? 0 : CIEL_ERR_IO;
}
