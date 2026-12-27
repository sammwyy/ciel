#ifndef CIEL_UAPI_WATCH_H
#define CIEL_UAPI_WATCH_H

#include "apps.h"

enum {
    CIEL_WATCH_CREATE = 1, CIEL_WATCH_REMOVE, CIEL_WATCH_MODIFY,
    CIEL_WATCH_RESCAN
};

typedef struct {
    unsigned type;
    char name[CIEL_NAME_MAX];
} ciel_file_event_t;

#endif
