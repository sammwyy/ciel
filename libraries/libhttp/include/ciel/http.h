#pragma once
#include <stdbool.h>

/* Callbacks borrow their arguments only until return. Nonzero cancels. */
typedef struct {
    const char *url, *agent, *ca, *resolve;
    unsigned redirects;
    bool head, follow, skip_error_body;
    void *context;
    int (*body)(void *, const void *, unsigned);
    int (*header)(void *, const char *);
    void (*request)(void *, bool https, const char *host, const char *path);
} ciel_http_options_t;

/* Synchronous, one transfer per process. Returns HTTP status or -1.
 * Error strings have static lifetime. Plain HTTP requires an explicit URL. */
int ciel_http_fetch(const ciel_http_options_t *options, const char **error);
