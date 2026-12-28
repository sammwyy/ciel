#include <ciel/api.h>
#include <ciel/crypto.h>
#include <ciel/string.h>
#include <ciel/tls_client.h>
#include <mbedtls/memory_buffer_alloc.h>
#include <mbedtls/platform.h>
#include <mbedtls/ssl.h>
#include <psa/crypto.h>
#include "tls_roots.h"
#include <ciel/transport.h>

/* One process-owned TCP stream. Keep the allocator private to its owner. */
struct ciel_tls {
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config config;
    mbedtls_x509_crt ca;
    int active, fd;
    int64_t now;
    uint32_t pool[24 * 1024];
};
static ciel_tls_t client;

void tls_abort(int status)
{
    ciel_exit(status);
}

/* The freestanding port has no printf. Report a formatting failure to
 * optional X.509 diagnostic routines, including for static SDK links. */
int tls_format(char *s, size_t n, const char *fmt, ...)
{
    (void)fmt;
    if (n)
        s[0] = 0;
    return -1;
}

int64_t tls_time(int64_t *out)
{
    if (out)
        *out = client.now;
    return client.now;
}

struct tm *mbedtls_platform_gmtime_r(const int64_t *time, struct tm *t)
{
    if (*time < 0 || *time > 253402300799LL)
        return NULL;
    unsigned days = *time / 86400, seconds = *time % 86400;
    int year = 1970;
    unsigned leap;
    for (;;) {
        leap = !(year % 4) && (year % 100 || !(year % 400));
        if (days < 365 + leap)
            break;
        days -= 365 + leap;
        year++;
    }
    static const unsigned char months[] = {31,28,31,30,31,30,31,31,30,31,30,31};
    unsigned m = 0;
    while (m < 11) {
        unsigned count = months[m] + (m == 1 && leap);
        if (days < count)
            break;
        days -= count;
        m++;
    }
    *t = (struct tm){year-1900, m, days+1, seconds/3600, seconds/60%60, seconds%60};
    return t;
}

psa_status_t mbedtls_psa_external_get_random(mbedtls_psa_external_random_context_t *ctx,
                                             uint8_t *out, size_t size, size_t *done)
{
    (void)ctx;
    *done = 0;
    if (ciel_random_bytes(out, size))
        return PSA_ERROR_INSUFFICIENT_ENTROPY;
    *done = size;
    return PSA_SUCCESS;
}

static int random_bytes(void *ctx, unsigned char *dest, size_t n)
{
    (void)ctx;
    return ciel_random_bytes(dest, n);
}

static int receive(void *ctx, unsigned char *out, size_t size)
{
    ciel_tls_t *t = ctx;
    int n = ciel_stream_receive(t->fd, out, size);
    return n > 0 ? n : MBEDTLS_ERR_SSL_CONN_EOF;
}

static int transmit(void *ctx, const unsigned char *data, size_t size)
{
    int n = ciel_stream_transmit(((ciel_tls_t *)ctx)->fd, data, size);
    return n > 0 ? n : MBEDTLS_ERR_SSL_CONN_EOF;
}

/* The issuer is only a lookup key. Mbed TLS still verifies the full chain,
 * signatures, validity, usage, hostname and trust anchor. */
static int find_roots(void *ctx, const mbedtls_x509_crt *child, mbedtls_x509_crt **list)
{
    (void)ctx;
    *list = NULL;
    for (unsigned i = 0; i < sizeof(roots)/sizeof(roots[0]); i++) {
        if (child->issuer_raw.len != roots[i].length ||
            memcmp(child->issuer_raw.p, root_bytes + roots[i].name, roots[i].length))
            continue;
        if (!*list) {
            *list = mbedtls_calloc(1, sizeof(**list));
            if (!*list)
                return MBEDTLS_ERR_X509_ALLOC_FAILED;
        }
        if (mbedtls_x509_crt_parse_der_nocopy(*list, root_bytes + roots[i].start, roots[i].size)) {
            mbedtls_x509_crt_free(*list);
            mbedtls_free(*list);
            *list = NULL;
            return MBEDTLS_ERR_X509_INVALID_FORMAT;
        }
    }
    return 0;
}

static int private_ca(ciel_tls_t *t, const char *path)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return 0;
    uint64_t size;
    int ok = !ciel_file_size(fd, &size) && size && size <= 8192;
    unsigned char *pem = ok ? mbedtls_calloc(1, size+1) : NULL;
    unsigned used = 0;
    while (pem && used < size) {
        int n = ciel_read(fd, pem+used, size-used);
        if (n <= 0)
            break;
        used += n;
    }
    ciel_close(fd);
    ok = pem && used == size && !mbedtls_x509_crt_parse(&t->ca, pem, used+1) &&
         mbedtls_x509_crt_get_ca_istrue(&t->ca) && !t->ca.next;
    mbedtls_free(pem);
    return ok;
}

enum { BAD_CA = -100, BAD_TIME, BAD_NAME, NO_ENTROPY, BAD_CERT, HANDSHAKE, EXPIRED, FUTURE };

const char *ciel_tls_error(int status)
{
    switch (status) {
    case BAD_CA: return "Cannot read PEM trust anchor";
    case BAD_TIME: return "TLS requires a valid UTC clock";
    case BAD_NAME: return "TLS requires a DNS hostname";
    case NO_ENTROPY: return "TLS needs a secure random source";
    case BAD_CERT: return "TLS certificate verification failed";
    case EXPIRED: return "TLS certificate has expired";
    case FUTURE: return "TLS certificate is not yet valid";
    case HANDSHAKE: return "TLS handshake failed";
    default: return ciel_strerror(status);
    }
}

void ciel_tls_close(ciel_tls_t *t)
{
    if (!t || !t->active)
        return;
    if (t->fd >= 0)
        ciel_stream_disconnect(t->fd);
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->config);
    mbedtls_x509_crt_free(&t->ca);
    mbedtls_psa_crypto_free();
    mbedtls_memory_buffer_alloc_free();
    ciel_secret_clear(t, sizeof(*t));
}

static int dns_name(const char *name)
{
    unsigned label = 0, letters = 0;
    for (const char *s = name; *s; s++) {
        if (s-name >= 253)
            return 0;
        if (*s == '.') {
            if (!label || s[-1] == '-')
                return 0;
            label = 0;
            continue;
        }
        if ((*s | 32) >= 'a' && (*s | 32) <= 'z')
            letters++;
        else if ((*s < '0' || *s > '9') && (!label || *s != '-'))
            return 0;
        if (++label > 63)
            return 0;
    }
    return letters && label && name[strlen(name)-1] != '-';
}

int ciel_tls_open(ciel_tls_t **out, const char *name, const char *endpoint, const char *ca)
{
    if (!out || !name || !endpoint)
        return CIEL_ERR_INVALID;
    *out = NULL;
    if (!dns_name(name))
        return BAD_NAME;
    ciel_tls_t *t = &client;
    if (t->active)
        return CIEL_ERR_BUSY;
    uint64_t now;
    if (ciel_wall_time(&now))
        return BAD_TIME;
    uint8_t check;
    if (ciel_random_bytes(&check, 1))
        return NO_ENTROPY;
    t->active = 1;
    t->fd = -1;
    t->now = now;
    mbedtls_memory_buffer_alloc_init((uint8_t *)t->pool, sizeof(t->pool));
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->config);
    mbedtls_x509_crt_init(&t->ca);
    int status = HANDSHAKE;
    if (psa_crypto_init() != PSA_SUCCESS ||
        mbedtls_ssl_config_defaults(&t->config, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT))
        goto fail;
    mbedtls_ssl_conf_authmode(&t->config, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_rng(&t->config, random_bytes, NULL);
    if (ca) {
        if (!private_ca(t, ca)) {
            status = BAD_CA;
            goto fail;
        }
        mbedtls_ssl_conf_ca_chain(&t->config, &t->ca, NULL);
    } else
        mbedtls_ssl_conf_ca_cb(&t->config, find_roots, NULL);
    if (mbedtls_ssl_setup(&t->ssl, &t->config) || mbedtls_ssl_set_hostname(&t->ssl, name))
        goto fail;
    t->fd = ciel_stream_dial(endpoint);
    if (t->fd < 0) {
        status = t->fd;
        goto fail;
    }
    mbedtls_ssl_set_bio(&t->ssl, t, transmit, receive, NULL);
    int result = mbedtls_ssl_handshake(&t->ssl);
    uint32_t flags = mbedtls_ssl_get_verify_result(&t->ssl);
    if (result || flags) {
        status = result == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED ? BAD_CERT : HANDSHAKE;
        if (status == BAD_CERT && flags != UINT32_MAX) {
            if (flags & MBEDTLS_X509_BADCERT_EXPIRED)
                status = EXPIRED;
            else if (flags & MBEDTLS_X509_BADCERT_FUTURE)
                status = FUTURE;
        }
        goto fail;
    }
    *out = t;
    return 0;
fail:
    ciel_tls_close(t);
    return status;
}

int ciel_tls_write(ciel_tls_t *t, const void *data, unsigned n)
{
    const unsigned char *p = data;
    while (n) {
        int written = mbedtls_ssl_write(&t->ssl, p, n);
        if (written <= 0)
            return CIEL_ERR_IO;
        p += written;
        n -= written;
    }
    return 0;
}

int ciel_tls_read(ciel_tls_t *t, void *data, unsigned n)
{
    int got = mbedtls_ssl_read(&t->ssl, data, n);
    if (got == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
        return 0;
    return got > 0 ? got : CIEL_ERR_IO;
}
