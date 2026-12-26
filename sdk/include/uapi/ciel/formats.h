#ifndef CIEL_UAPI_FORMATS_H
#define CIEL_UAPI_FORMATS_H
#include <stdint.h>

/* On-disk v1 record shared by document identification and libmedia. */
typedef struct {
    uint8_t version, family, abi, capabilities, offset, length;
    char format[12], mime[24], soname[64];
    uint8_t signature[8];
} ciel_format_t;

#endif
