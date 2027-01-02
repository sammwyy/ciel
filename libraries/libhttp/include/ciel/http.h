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

/* A nonzero expanded_limit opts into gzip decoding. Identity responses
 * with a strong ETag can resume interrupted reads, at most twice. */
int ciel_http_download(const ciel_http_options_t *options, unsigned expanded_limit,
                       const char **error);
/* Submit an already URL-encoded form. Never retry or replay its payload.
 * With follow set, 301/302/303 switch to GET; 307/308 are not followed. */
int http_post_form(const ciel_http_options_t *options, const char *encoded,
                   unsigned expanded_limit, const char **error);
/* Fetch the initial URL then origin-relative paths, without redirects.
 * request() marks body boundaries. Stops at the first non-200 response. */
int ciel_http_batch(const ciel_http_options_t *options, const char *const *paths,
                    unsigned extra, const char **error);

/* Exact inclusive byte ranges of one resource, streamed in request order.
 * Multiple ranges require a strong ETag. Discard partial output on failure.
 * Returns 206 only after every response passes validation. */
typedef struct { unsigned first, last; } ciel_http_range_t;
int ciel_http_ranges(const ciel_http_options_t *options, const ciel_http_range_t *ranges,
                     unsigned count, const char **error);

typedef struct {
    bool enabled;
    char http_proxy[128];  /* host:port */
    char https_proxy[128]; /* host:port (defaults to http_proxy if empty) */
    char bypass[256];      /* comma-separated hostnames / .domain suffixes */
} ciel_http_proxy_t;

void ciel_http_proxy_load(ciel_http_proxy_t *out);
int ciel_http_proxy_save(const ciel_http_proxy_t *cfg);
