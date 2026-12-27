#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    unsigned at, removed, added, offset;
} ciel_edit_t;

typedef struct {
    ciel_edit_t edits[128];
    char bytes[8192];
    unsigned applied, recorded;
} ciel_history_t;

/* Optional sparse line index. One newline count per complete 4 KiB;
 * larger documents keep working beyond the indexed prefix. */
typedef struct {
    unsigned before[64], valid;
    struct { unsigned at, row; } wrap[64];
    unsigned columns, wrapped;
    unsigned token_start[64], lexed;
} ciel_line_index_t;

/* Zero initialize, then supply storage and capacity or a grow callback.
 * Grow must preserve existing bytes and leave the old buffer intact on
 * failure. It may round *size up. History is optional and belongs to
 * this document only. */
typedef struct {
    char *data;
    unsigned capacity, length, gap, cursor, anchor;
    char *(*grow)(void *context, unsigned *size);
    void *context;
    ciel_history_t *history;
    ciel_line_index_t *lines;
} ciel_document_t;

/* Several gap buffers can share one resizable arena. Keep document and
 * slot addresses stable. Reacquire data pointers after growth or detach. */
typedef struct ciel_document_slot ciel_document_slot_t;
typedef struct {
    ciel_document_slot_t *first;
    unsigned used;
} ciel_document_pool_t;
struct ciel_document_slot {
    ciel_document_slot_t *next;
    ciel_document_pool_t *pool;
    ciel_document_t *document;
};
void ciel_doc_attach(ciel_document_pool_t *, ciel_document_slot_t *, ciel_document_t *);
void ciel_doc_detach(ciel_document_slot_t *);

static inline char ciel_doc_byte(const ciel_document_t *doc, unsigned at)
{
    return at < doc->length ? doc->data[at < doc->gap ? at : at + (doc->capacity - doc->length)] : 0;
}

bool ciel_doc_reserve(ciel_document_t *doc, unsigned size);
/* Adopt the first length bytes as a newly loaded document. */
bool ciel_doc_reset(ciel_document_t *doc, unsigned length);
char *ciel_doc_flatten(ciel_document_t *doc);
/* Byte offsets, non-overlapping source text. Edits collapse the selection. */
bool ciel_doc_edit(ciel_document_t *doc, unsigned at, unsigned remove, const char *text, unsigned size);
bool ciel_doc_replay(ciel_document_t *doc, bool redo);
bool ciel_doc_matches(const ciel_document_t *doc, unsigned at, const char *query, unsigned size);
unsigned ciel_doc_line_start(const ciel_document_t *doc, unsigned at);
unsigned ciel_doc_line_end(const ciel_document_t *doc, unsigned at);
/* Both line numbers and byte offsets are zero based. */
unsigned ciel_doc_line(const ciel_document_t *doc, unsigned at);
unsigned ciel_doc_line_offset(const ciel_document_t *doc, unsigned line);
unsigned ciel_doc_next(const ciel_document_t *doc, unsigned at);
unsigned ciel_doc_prev(const ciel_document_t *doc, unsigned at);
unsigned ciel_doc_columns(const ciel_document_t *doc, unsigned at, unsigned end);
unsigned ciel_doc_at_column(const ciel_document_t *doc, unsigned at, unsigned end, unsigned column);

/* Zero columns disables wrapping. end excludes CRLF; next == end for a
 * soft break. The last row ends at doc->length, including after a final LF. */
typedef struct { unsigned number, start, end, next; } ciel_text_row_t;
ciel_text_row_t ciel_doc_row_at(const ciel_document_t *doc, unsigned columns, unsigned position);
ciel_text_row_t ciel_doc_row(const ciel_document_t *doc, unsigned columns, unsigned number);
bool ciel_doc_row_next(const ciel_document_t *doc, unsigned columns, ciel_text_row_t *row);

enum { CIEL_TEXT_NORMAL, CIEL_TEXT_KEYWORD, CIEL_TEXT_COMMENT, CIEL_TEXT_LITERAL,
       CIEL_TEXT_DIRECTIVE };
typedef struct { unsigned end, kind; } ciel_token_t;
/* C lexical spans. Seek once, then advance from the previous exclusive end. */
ciel_token_t ciel_doc_c_at(const ciel_document_t *doc, unsigned position);
ciel_token_t ciel_doc_c_next(const ciel_document_t *doc, unsigned start);
