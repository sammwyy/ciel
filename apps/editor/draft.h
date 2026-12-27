#pragma once
#include <ciel/document.h>

bool draft_save(ciel_document_t *document);
bool draft_restore(ciel_document_t *empty);
void draft_clear(void);
