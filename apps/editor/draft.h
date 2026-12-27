#pragma once
#include <ciel/api.h>
#include <ciel/document.h>

typedef struct {
    int fd;
    unsigned index;
    char path[CIEL_PATH_MAX];
} draft_t;

bool draft_save(draft_t *, ciel_document_t *document);
bool draft_restore(draft_t *, ciel_document_t *empty);
void draft_clear(draft_t *);
