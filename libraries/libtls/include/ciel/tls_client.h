#pragma once

typedef struct ciel_tls ciel_tls_t;

enum {
    CIEL_CERT_BUILTIN = 0,
    CIEL_CERT_SYSTEM  = 1,
    CIEL_CERT_USER    = 2
};

typedef struct {
    char subject[128];
    char issuer[128];
    char valid_from[24];
    char valid_to[24];
    char serial[48];
    char fingerprint[65]; /* lowercase SHA-256 hex */
    char filename[64];
    unsigned source;      /* CIEL_CERT_BUILTIN / SYSTEM / USER */
    unsigned is_ca;
    unsigned disabled;
} ciel_tls_cert_info_t;

/* Verify the DNS name independently of the host:port used for routing.
 * A private PEM CA replaces (never augments) the default trust store. */
int ciel_tls_open(ciel_tls_t **out, const char *name, const char *endpoint, const char *ca);
/* Upgrade an already-connected TCP stream descriptor (e.g. HTTP CONNECT tunnel). */
int ciel_tls_open_fd(ciel_tls_t **out, const char *name, int fd, const char *ca);
int ciel_tls_write(ciel_tls_t *tls, const void *data, unsigned length);
int ciel_tls_read(ciel_tls_t *tls, void *data, unsigned length);
void ciel_tls_close(ciel_tls_t *tls);
const char *ciel_tls_error(int status);

/* File-based & built-in CA certificate store management. */
unsigned ciel_tls_cert_builtin_count(void);
int ciel_tls_cert_builtin_info(unsigned index, ciel_tls_cert_info_t *out);
int ciel_tls_cert_file_info(const char *path, unsigned source, ciel_tls_cert_info_t *out);
int ciel_tls_cert_is_disabled(const char *fingerprint);
int ciel_tls_cert_set_disabled(const char *fingerprint, int disabled);
int ciel_tls_cert_install(const char *src_path, int system_scope, char *dst_out, unsigned dst_cap);
int ciel_tls_cert_remove(const char *path);
