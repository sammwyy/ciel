#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { URL_SIZE = 2048, FORM_BYTES = 8192 };
enum { LOAD_ASSET, LOAD_PAGE, LOAD_FILE, LOAD_MEDIA };

/* Shared only with the loader child. The parent consumes the result after
 * wait; the body goes straight to a separate, discard-on-close descriptor. */
typedef struct {
    char url[URL_SIZE], effective[URL_SIZE], form[FORM_BYTES], error[112];
    unsigned limit, size;
    char filename[128];
    unsigned mode;
    bool local, plain, post, latin, attachment, binary;
} fetch_t;
