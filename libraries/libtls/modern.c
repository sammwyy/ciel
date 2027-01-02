#include <stdbool.h>
#include <ciel/api.h>
#include <ciel/apps.h>
#include <ciel/crypto.h>
#include <ciel/string.h>
#include <ciel/tls_client.h>
#include <mbedtls/memory_buffer_alloc.h>
#include <mbedtls/oid.h>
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

static void hex_bytes(const uint8_t *in, size_t n, char *out)
{
    static const char hd[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2] = hd[in[i] >> 4];
        out[i * 2 + 1] = hd[in[i] & 15];
    }
    out[n * 2] = 0;
}

static void cert_fingerprint(const uint8_t *der, size_t len, char out[65])
{
    uint8_t digest[32];
    if (ciel_sha256(der, len, digest) == 0)
        hex_bytes(digest, 32, out);
    else
        out[0] = 0;
}

static bool has_cert_ext(const char *name)
{
    size_t n = strlen(name);
    if (n < 5)
        return false;
    const char *ext = name + n - 4;
    return (!strcmp(ext, ".pem") || !strcmp(ext, ".crt") ||
            !strcmp(ext, ".PEM") || !strcmp(ext, ".CRT"));
}

static bool fp_in_file(const char *path, const char *fp)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return false;
    char buf[512], line[72];
    unsigned lp = 0;
    bool found = false;
    int n;
    while (!found && (n = ciel_read(fd, buf, sizeof(buf))) > 0) {
        for (int i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\n' || c == '\r') {
                line[lp] = 0;
                if (lp == 64 && !strcmp(line, fp)) {
                    found = true;
                    break;
                }
                lp = 0;
            } else if (lp + 1 < sizeof(line))
                line[lp++] = (c >= 'A' && c <= 'F') ? (char)(c + 32) : c;
        }
    }
    if (!found && lp == 64) {
        line[lp] = 0;
        if (!strcmp(line, fp))
            found = true;
    }
    ciel_close(fd);
    return found;
}

int ciel_tls_cert_is_disabled(const char *fingerprint)
{
    if (!fingerprint || strlen(fingerprint) != 64)
        return 0;
    char path[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_PATH_USER_CERTS, "disabled.list", path, sizeof(path)) &&
        fp_in_file(path, fingerprint))
        return 1;
    if (!ciel_path(CIEL_PATH_GLOBAL_CERTS, "disabled.list", path, sizeof(path)) &&
        fp_in_file(path, fingerprint))
        return 1;
    return 0;
}

int ciel_tls_cert_set_disabled(const char *fingerprint, int disabled)
{
    if (!fingerprint || strlen(fingerprint) != 64)
        return CIEL_ERR_INVALID;
    char dir[CIEL_PATH_MAX], path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CERTS, NULL, dir, sizeof(dir)) ||
        ciel_path(CIEL_PATH_USER_CERTS, "disabled.list", path, sizeof(path)))
        return CIEL_ERR_IO;
    ciel_mkdir(dir);
    /* Read existing list (up to 4 KiB = ~62 disabled fingerprints) */
    char old[4096], out[4096];
    unsigned old_len = 0, out_len = 0;
    int fd = ciel_open(path);
    if (fd >= 0) {
        int r = ciel_read(fd, old, sizeof(old) - 1);
        if (r > 0)
            old_len = (unsigned)r;
        ciel_close(fd);
    }
    old[old_len] = 0;
    bool present = false;
    unsigned pos = 0;
    while (pos < old_len) {
        unsigned start = pos;
        while (pos < old_len && old[pos] != '\n' && old[pos] != '\r')
            pos++;
        unsigned len = pos - start;
        while (pos < old_len && (old[pos] == '\n' || old[pos] == '\r'))
            pos++;
        if (len != 64)
            continue;
        if (!memcmp(old + start, fingerprint, 64)) {
            present = true;
            if (!disabled)
                continue;
        }
        if (out_len + 65 < sizeof(out)) {
            memcpy(out + out_len, old + start, 64);
            out[out_len + 64] = '\n';
            out_len += 65;
        }
    }
    if (disabled && !present) {
        if (out_len + 65 >= sizeof(out))
            return CIEL_ERR_NO_MEMORY;
        memcpy(out + out_len, fingerprint, 64);
        out[out_len + 64] = '\n';
        out_len += 65;
    }
    return ciel_replace_file(path, -1, out, out_len);
}

static void scan_cert_dir_for_issuer(const char *dir, const mbedtls_x509_crt *child,
                                     mbedtls_x509_crt **list, bool skip_bundle)
{
    int dfd = ciel_opendir(dir);
    if (dfd < 0)
        return;
    ciel_dirent_t ent;
    while (ciel_readdir(dfd, &ent) == 1) {
        if (ent.type != CIEL_DIRENT_FILE || !has_cert_ext(ent.name))
            continue;
        if (skip_bundle && !strcmp(ent.name, "mozilla-roots.pem"))
            continue;
        char full[CIEL_PATH_MAX];
        if (ciel_path_join(dir, ent.name, full, sizeof(full)))
            continue;
        int fd = ciel_open(full);
        if (fd < 0)
            continue;
        uint64_t sz = 0;
        if (ciel_file_size(fd, &sz) || !sz || sz > 8192) {
            ciel_close(fd);
            continue;
        }
        unsigned char *buf = mbedtls_calloc(1, (size_t)sz + 1);
        unsigned used = 0;
        while (buf && used < sz) {
            int n = ciel_read(fd, buf + used, (unsigned)(sz - used));
            if (n <= 0)
                break;
            used += (unsigned)n;
        }
        ciel_close(fd);
        if (buf && used == sz) {
            mbedtls_x509_crt tmp;
            mbedtls_x509_crt_init(&tmp);
            if (!mbedtls_x509_crt_parse(&tmp, buf, used + 1)) {
                for (mbedtls_x509_crt *c = &tmp; c; c = c->next) {
                    if (!mbedtls_x509_crt_get_ca_istrue(c))
                        continue;
                    if (c->subject_raw.len != child->issuer_raw.len ||
                        memcmp(c->subject_raw.p, child->issuer_raw.p, child->issuer_raw.len))
                        continue;
                    char fp[65];
                    cert_fingerprint(c->raw.p, c->raw.len, fp);
                    if (ciel_tls_cert_is_disabled(fp))
                        continue;
                    if (!*list) {
                        *list = mbedtls_calloc(1, sizeof(**list));
                        if (!*list)
                            break;
                    }
                    mbedtls_x509_crt_parse_der(*list, c->raw.p, c->raw.len);
                }
            }
            mbedtls_x509_crt_free(&tmp);
        }
        mbedtls_free(buf);
    }
    ciel_close(dfd);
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
        char fp[65];
        cert_fingerprint(root_bytes + roots[i].start, roots[i].size, fp);
        if (ciel_tls_cert_is_disabled(fp))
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
    char dir[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_PATH_CERTS, NULL, dir, sizeof(dir)))
        scan_cert_dir_for_issuer(dir, child, list, true);
    if (!ciel_path(CIEL_PATH_GLOBAL_CERTS, NULL, dir, sizeof(dir)))
        scan_cert_dir_for_issuer(dir, child, list, false);
    if (!ciel_path(CIEL_PATH_USER_CERTS, NULL, dir, sizeof(dir)))
        scan_cert_dir_for_issuer(dir, child, list, false);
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

static int tls_open_common(ciel_tls_t **out, const char *name, const char *endpoint,
                           int existing_fd, const char *ca)
{
    if (!out || !name || (!endpoint && existing_fd < 0))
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
    t->fd = existing_fd >= 0 ? existing_fd : ciel_stream_dial(endpoint);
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
        if (existing_fd >= 0)
            t->fd = -1;
        goto fail;
    }
    *out = t;
    return 0;
fail:
    if (existing_fd >= 0)
        t->fd = -1;
    ciel_tls_close(t);
    return status;
}

int ciel_tls_open(ciel_tls_t **out, const char *name, const char *endpoint, const char *ca)
{
    return tls_open_common(out, name, endpoint, -1, ca);
}

int ciel_tls_open_fd(ciel_tls_t **out, const char *name, int fd, const char *ca)
{
    return tls_open_common(out, name, NULL, fd, ca);
}

static void format_dn(const mbedtls_x509_name *dn, char *out, size_t cap)
{
    static const uint8_t oid_cn[] = {0x55, 0x04, 0x03};
    static const uint8_t oid_o[]  = {0x55, 0x04, 0x0a};
    static const uint8_t oid_ou[] = {0x55, 0x04, 0x0b};
    const mbedtls_x509_name *cn = NULL, *org = NULL, *ou = NULL, *first = NULL;
    for (const mbedtls_x509_name *n = dn; n; n = n->next) {
        if (!n->val.p || !n->val.len)
            continue;
        if (!first)
            first = n;
        if (n->oid.len == 3 && !memcmp(n->oid.p, oid_cn, 3))
            cn = n;
        else if (n->oid.len == 3 && !memcmp(n->oid.p, oid_o, 3))
            org = n;
        else if (n->oid.len == 3 && !memcmp(n->oid.p, oid_ou, 3))
            ou = n;
    }
    const mbedtls_x509_name *pick = cn ? cn : org ? org : ou ? ou : first;
    if (!pick || !cap) {
        if (cap)
            out[0] = 0;
        return;
    }
    size_t len = pick->val.len < cap - 1 ? pick->val.len : cap - 1;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = pick->val.p[i];
        out[i] = (ch >= 32 && ch != 127) ? (char)ch : '?';
    }
    out[len] = 0;
    if (cn && org && org != cn && len + 4 < cap) {
        size_t olen = org->val.len;
        if (len + 3 + olen >= cap)
            olen = cap - len - 4;
        if (olen > 0) {
            out[len++] = ' ';
            out[len++] = '(';
            for (size_t i = 0; i < olen; i++) {
                unsigned char ch = org->val.p[i];
                out[len++] = (ch >= 32 && ch != 127) ? (char)ch : '?';
            }
            out[len++] = ')';
            out[len] = 0;
        }
    }
}

static void format_date(const mbedtls_x509_time *t, char out[24])
{
    char y[12], m[12], d[12];
    ciel_u32(y, t->year > 0 ? (unsigned)t->year : 0);
    ciel_u32(m, t->mon > 0 ? (unsigned)t->mon : 0);
    ciel_u32(d, t->day > 0 ? (unsigned)t->day : 0);
    unsigned p = 0;
    p += ciel_strlcpy(out + p, y, 24 - p);
    if (p < 23) out[p++] = '-';
    if (t->mon < 10 && p < 23) out[p++] = '0';
    p += ciel_strlcpy(out + p, m, 24 - p);
    if (p < 23) out[p++] = '-';
    if (t->day < 10 && p < 23) out[p++] = '0';
    ciel_strlcpy(out + p, d, 24 - p);
}

static void fill_cert_info(const mbedtls_x509_crt *c, unsigned source,
                           const char *filename, ciel_tls_cert_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->source = source;
    out->is_ca = mbedtls_x509_crt_get_ca_istrue(c) ? 1u : 0u;
    format_dn(&c->subject, out->subject, sizeof(out->subject));
    format_dn(&c->issuer, out->issuer, sizeof(out->issuer));
    format_date(&c->valid_from, out->valid_from);
    format_date(&c->valid_to, out->valid_to);
    static const char hd[] = "0123456789abcdef";
    unsigned sp = 0;
    for (size_t i = 0; i < c->serial.len && sp + 3 < sizeof(out->serial); i++) {
        if (i)
            out->serial[sp++] = ':';
        out->serial[sp++] = hd[c->serial.p[i] >> 4];
        out->serial[sp++] = hd[c->serial.p[i] & 15];
    }
    out->serial[sp] = 0;
    cert_fingerprint(c->raw.p, c->raw.len, out->fingerprint);
    out->disabled = (unsigned)ciel_tls_cert_is_disabled(out->fingerprint);
    if (filename)
        ciel_strlcpy(out->filename, filename, sizeof(out->filename));
}

unsigned ciel_tls_cert_builtin_count(void)
{
    return (unsigned)(sizeof(roots) / sizeof(roots[0]));
}

int ciel_tls_cert_builtin_info(unsigned index, ciel_tls_cert_info_t *out)
{
    if (!out || index >= sizeof(roots) / sizeof(roots[0]))
        return CIEL_ERR_INVALID;
    if (client.active)
        return CIEL_ERR_BUSY;
    uint32_t scratch[4096];
    mbedtls_memory_buffer_alloc_init((uint8_t *)scratch, sizeof(scratch));
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int rc = mbedtls_x509_crt_parse_der_nocopy(&crt, root_bytes + roots[index].start,
                                               roots[index].size);
    if (!rc)
        fill_cert_info(&crt, CIEL_CERT_BUILTIN, "mozilla-roots.pem", out);
    mbedtls_x509_crt_free(&crt);
    mbedtls_memory_buffer_alloc_free();
    return rc ? CIEL_ERR_INVALID : 0;
}

int ciel_tls_cert_file_info(const char *path, unsigned source, ciel_tls_cert_info_t *out)
{
    if (!path || !out)
        return CIEL_ERR_INVALID;
    if (client.active)
        return CIEL_ERR_BUSY;
    int fd = ciel_open(path);
    if (fd < 0)
        return fd;
    uint64_t sz = 0;
    if (ciel_file_size(fd, &sz) || !sz || sz > 8192) {
        ciel_close(fd);
        return CIEL_ERR_INVALID;
    }
    unsigned char buf[8193];
    unsigned used = 0;
    while (used < sz) {
        int n = ciel_read(fd, buf + used, (unsigned)(sz - used));
        if (n <= 0)
            break;
        used += (unsigned)n;
    }
    ciel_close(fd);
    if (used != sz)
        return CIEL_ERR_IO;
    buf[used] = 0;
    uint32_t scratch[4096];
    mbedtls_memory_buffer_alloc_init((uint8_t *)scratch, sizeof(scratch));
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int rc = mbedtls_x509_crt_parse(&crt, buf, used + 1);
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/')
            base = p + 1;
    if (!rc)
        fill_cert_info(&crt, source, base, out);
    mbedtls_x509_crt_free(&crt);
    mbedtls_memory_buffer_alloc_free();
    return rc ? CIEL_ERR_INVALID : 0;
}

int ciel_tls_cert_install(const char *src_path, int system_scope, char *dst_out, unsigned dst_cap)
{
    if (!src_path || !*src_path)
        return CIEL_ERR_INVALID;
    ciel_tls_cert_info_t info;
    int rc = ciel_tls_cert_file_info(src_path, system_scope ? CIEL_CERT_SYSTEM : CIEL_CERT_USER, &info);
    if (rc)
        return rc;
    if (!info.is_ca)
        return CIEL_ERR_INVALID;
    int sfd = ciel_open(src_path);
    if (sfd < 0)
        return sfd;
    uint64_t sz = 0;
    if (ciel_file_size(sfd, &sz) || !sz || sz > 8192) {
        ciel_close(sfd);
        return CIEL_ERR_INVALID;
    }
    unsigned char buf[8192];
    unsigned used = 0;
    while (used < sz) {
        int n = ciel_read(sfd, buf + used, (unsigned)(sz - used));
        if (n <= 0)
            break;
        used += (unsigned)n;
    }
    ciel_close(sfd);
    if (used != sz)
        return CIEL_ERR_IO;
    char dir[CIEL_PATH_MAX], dst[CIEL_PATH_MAX];
    unsigned kind = system_scope ? CIEL_PATH_GLOBAL_CERTS : CIEL_PATH_USER_CERTS;
    if (ciel_path(kind, NULL, dir, sizeof(dir)))
        return CIEL_ERR_IO;
    ciel_mkdir(dir);
    /* Ensure .pem/.crt extension on sanitized basename */
    char name[64];
    const char *base = info.filename[0] ? info.filename : "custom-ca.pem";
    unsigned np = 0;
    for (const char *p = base; *p && np + 5 < sizeof(name); p++) {
        char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_')
            name[np++] = c;
    }
    name[np] = 0;
    if (!has_cert_ext(name))
        ciel_strlcpy(name + np, ".pem", sizeof(name) - np);
    if (ciel_path_join(dir, name, dst, sizeof(dst)))
        return CIEL_ERR_INVALID;
    rc = ciel_replace_file(dst, -1, buf, used);
    if (!rc && dst_out && dst_cap)
        ciel_strlcpy(dst_out, dst, dst_cap);
    return rc;
}

int ciel_tls_cert_remove(const char *path)
{
    if (!path || !*path)
        return CIEL_ERR_INVALID;
    return ciel_unlink(path);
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
