#pragma once

typedef struct ciel_tls ciel_tls_t;

/* Verify the DNS name independently of the host:port used for routing.
 * A private PEM CA replaces (never augments) the default trust store. */
int ciel_tls_open(ciel_tls_t **out, const char *name, const char *endpoint, const char *ca);
int ciel_tls_write(ciel_tls_t *tls, const void *data, unsigned length);
int ciel_tls_read(ciel_tls_t *tls, void *data, unsigned length);
void ciel_tls_close(ciel_tls_t *tls);
const char *ciel_tls_error(int status);
