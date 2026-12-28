#include <ciel/document.h>
#include <ciel/string.h>
#include <ciel/text.h>

enum { STRIDE = 4096 };

static void move_gap(ciel_document_t *d, unsigned at)
{
    unsigned width = d->capacity - d->length;
    if (at < d->gap)
        memmove(d->data + at + width, d->data + at, d->gap - at);
    else if (at > d->gap)
        memmove(d->data + d->gap, d->data + d->gap + width, at - d->gap);
    d->gap = at;
}

bool ciel_doc_reset(ciel_document_t *d, unsigned length)
{
    if (length > d->capacity)
        return false;
    d->gap = d->length = length;
    d->anchor = d->cursor = 0;
    if (d->history)
        d->history->applied = d->history->recorded = 0;
    if (d->lines) {
        d->lines->valid = 0;
        d->lines->columns = d->lines->wrapped = 0;
        d->lines->lexed = 0;
    }
    return true;
}

char *ciel_doc_flatten(ciel_document_t *d)
{
    move_gap(d, d->length);
    return d->data;
}

bool ciel_doc_reserve(ciel_document_t *d, unsigned size)
{
    if (size <= d->capacity)
        return true;
    if (!d->grow)
        return false;
    char *grown = d->grow(d->context, &size);
    if (!grown)
        return false;
    unsigned suffix = d->length - d->gap;
    if (suffix)
        memmove(grown + size - suffix, grown + d->capacity - suffix, suffix);
    d->capacity = size;
    d->data = grown;
    return true;
}

static void replace_range(ciel_document_t *d, unsigned at, unsigned remove, const char *text, unsigned size)
{
    move_gap(d, at);
    d->length -= remove;
    if (size)
        memcpy(d->data + at, text, size);
    d->length += size;
    d->cursor = d->anchor = d->gap = at + size;
    if (d->lines && d->lines->valid > at / STRIDE)
        d->lines->valid = at / STRIDE;
    if (d->lines && d->lines->lexed > at / STRIDE)
        d->lines->lexed = at / STRIDE;
    /* A replacement may complete the UTF-8 scalar just before the gap. */
    if (d->lines)
        while (d->lines->wrapped && d->lines->wrap[d->lines->wrapped-1].at >= (at > 3 ? at-3 : 0))
            d->lines->wrapped--;
}

bool ciel_doc_edit(ciel_document_t *d, unsigned at, unsigned remove, const char *text, unsigned size)
{
    if ((size && !text) || at > d->length || remove > d->length - at ||
        size > ~0u - (d->length - remove) || !ciel_doc_reserve(d, d->length - remove + size))
        return false;
    ciel_history_t *h = d->history;
    if (h && (remove > sizeof(h->bytes) || size > sizeof(h->bytes) - remove)) {
        h->applied = h->recorded = 0;
    } else if (h) {
        unsigned bytes = remove + size, applied = h->applied;
        ciel_edit_t *edits = h->edits;
        char *history = h->bytes;
        unsigned used = applied ? edits[applied - 1].offset + edits[applied - 1].removed +
                                  edits[applied - 1].added : 0;
        unsigned drop = 0, skip = 0;
        while (applied - drop >= sizeof(h->edits) / sizeof(*edits) ||
               used - skip + bytes > sizeof(h->bytes)) {
            skip += edits[drop].removed + edits[drop].added;
            drop++;
        }
        if (drop) {
            applied -= drop;
            used -= skip;
            memmove(history, history + skip, used);
            memmove(edits, edits + drop, applied * sizeof(*edits));
            for (unsigned i = 0; i < applied; i++)
                edits[i].offset -= skip;
        }
        edits[applied++] = (ciel_edit_t){at, remove, size, used};
        h->recorded = h->applied = applied;
        for (unsigned i = 0; i < remove; i++)
            history[used++] = ciel_doc_byte(d, at + i);
        if (size)
            memcpy(history + used, text, size);
    }
    replace_range(d, at, remove, text, size);
    return true;
}

bool ciel_doc_replay(ciel_document_t *d, bool redo)
{
    ciel_history_t *h = d->history;
    if (!h || (redo ? h->applied == h->recorded : !h->applied))
        return false;
    ciel_edit_t e = h->edits[redo ? h->applied++ : --h->applied];
    replace_range(d, e.at, redo ? e.removed : e.added,
                  h->bytes + e.offset + (redo ? e.removed : 0),
                  redo ? e.added : e.removed);
    return true;
}

bool ciel_doc_matches(const ciel_document_t *d, unsigned at, const char *query, unsigned n)
{
    if (!query || !n || at > d->length || n > d->length - at)
        return false;
    for (unsigned i = 0; i < n; i++)
        if (ciel_doc_byte(d, at + i) != query[i])
            return false;
    return true;
}

unsigned ciel_doc_line_start(const ciel_document_t *d, unsigned position)
{
    if (position > d->length)
        position = d->length;
    while (position && ciel_doc_byte(d, position - 1) != '\n')
        position--;
    return position;
}

unsigned ciel_doc_line_end(const ciel_document_t *d, unsigned position)
{
    if (position > d->length)
        return d->length;
    while (position < d->length && ciel_doc_byte(d, position) != '\n')
        position++;
    return position;
}

static unsigned checkpoint(const ciel_document_t *d, unsigned block)
{
    ciel_line_index_t *index = d->lines;
    unsigned count = index->valid ? index->before[index->valid - 1] : 0;
    while (index->valid < block) {
        unsigned start = index->valid * STRIDE;
        for (unsigned i = start; i < start + STRIDE; i++)
            count += ciel_doc_byte(d, i) == '\n';
        index->before[index->valid++] = count;
    }
    return index->before[block - 1];
}

static unsigned blocks(const ciel_document_t *d, unsigned end)
{
    if (!d->lines)
        return 0;
    unsigned n = sizeof(d->lines->before) / sizeof(*d->lines->before);
    return end / STRIDE < n ? end / STRIDE : n;
}

unsigned ciel_doc_line(const ciel_document_t *d, unsigned at)
{
    if (at > d->length)
        at = d->length;
    unsigned block = blocks(d, at);
    unsigned line = block ? checkpoint(d, block) : 0;
    for (unsigned i = block * STRIDE; i < at; i++)
        line += ciel_doc_byte(d, i) == '\n';
    return line;
}

unsigned ciel_doc_line_offset(const ciel_document_t *d, unsigned line)
{
    unsigned max = blocks(d, d->length), block = 0;
    while (line && block < max && checkpoint(d, block + 1) < line)
        block++;
    unsigned at = block * STRIDE;
    if (block)
        line -= d->lines->before[block - 1];
    while (line && at < d->length)
        if (ciel_doc_byte(d, at++) == '\n')
            line--;
    return at;
}

/* The gap can fall inside a sequence after a byte-preserving paste or undo. */
unsigned ciel_doc_next(const ciel_document_t *d, unsigned at)
{
    if (at >= d->length)
        return d->length;
    if (ciel_doc_byte(d, at) == '\r' && at + 1 < d->length && ciel_doc_byte(d, at + 1) == '\n')
        return at + 2;
    if ((uint8_t)ciel_doc_byte(d, at) < 128 && (uint8_t)ciel_doc_byte(d, at+1) < 128)
        return at + 1;
    ciel_cluster_t state = {0};
    for (unsigned start = at; at < d->length;) {
        char bytes[4];
        unsigned n = d->length - at < 4 ? d->length - at : 4;
        for (unsigned i = 0; i < n; i++)
            bytes[i] = ciel_doc_byte(d, at + i);
        uint32_t ch;
        unsigned size = ciel_utf8_decode(bytes, n, &ch);
        if (ciel_cluster_feed(&state, ch) && at != start)
            break;
        at += size;
    }
    return at;
}

unsigned ciel_doc_prev(const ciel_document_t *d, unsigned at)
{
    if (at > d->length)
        return d->length;
    if (!at)
        return 0;
    unsigned i = at-1;
    while (i && ((uint8_t)ciel_doc_byte(d, i) >= 128 || (uint8_t)ciel_doc_byte(d, i-1) >= 128 ||
                 (ciel_doc_byte(d, i) == '\n' && ciel_doc_byte(d, i-1) == '\r')))
        i--;
    unsigned last = i;
    while (i < at) {
        last = i;
        i = ciel_doc_next(d, i);
    }
    return last;
}

unsigned ciel_doc_columns(const ciel_document_t *d, unsigned at, unsigned end)
{
    if (end > d->length)
        end = d->length;
    unsigned count = 0;
    for (; at < end; at = ciel_doc_next(d, at))
        count++;
    return count;
}

unsigned ciel_doc_at_column(const ciel_document_t *d, unsigned at, unsigned end, unsigned column)
{
    if (end > d->length)
        end = d->length;
    if (at > end)
        return end;
    if (end > at && end < d->length && ciel_doc_byte(d, end) == '\n' && ciel_doc_byte(d, end - 1) == '\r')
        end--;
    while (column-- && at < end)
        at = ciel_doc_next(d, at);
    return at;
}

static ciel_text_row_t row_span(const ciel_document_t *d, unsigned columns, unsigned row, unsigned at)
{
    unsigned end = at;
    if (!columns)
        end = ciel_doc_line_end(d, at);
    else {
        while (end < d->length && columns-- && ciel_doc_byte(d, end) != '\n') {
            if (ciel_doc_byte(d, end) == '\r' && ciel_doc_byte(d, end+1) == '\n')
                break;
            end = ciel_doc_next(d, end);
        }
        if (ciel_doc_byte(d, end) == '\r' && ciel_doc_byte(d, end+1) == '\n')
            end++;
    }
    unsigned next = end;
    if (end < d->length && ciel_doc_byte(d, end) == '\n') {
        next++;
        if (end > at && ciel_doc_byte(d, end-1) == '\r')
            end--;
    }
    return (ciel_text_row_t){row, at, end, next};
}

bool ciel_doc_row_next(const ciel_document_t *d, unsigned columns, ciel_text_row_t *row)
{
    if (row->end >= d->length)
        return false;
    *row = row_span(d, columns, row->number+1, row->next);
    return true;
}

static ciel_text_row_t wrapped_row(const ciel_document_t *d, unsigned columns,
                                    unsigned position, unsigned number)
{
    ciel_line_index_t *index = d->lines;
    unsigned start = 0, row = 0;
    if (index) {
        if (index->columns != columns) {
            index->columns = columns;
            index->wrapped = 0;
        }
        for (unsigned i = 0; i < index->wrapped; i++) {
            if (index->wrap[i].at > position || index->wrap[i].row > number)
                break;
            start = index->wrap[i].at;
            row = index->wrap[i].row;
        }
    }
    ciel_text_row_t span = row_span(d, columns, row, start);
    while (span.number < number && span.next <= position && ciel_doc_row_next(d, columns, &span)) {
        if (index && index->wrapped < sizeof(index->wrap) / sizeof(index->wrap[0])) {
            unsigned i = index->wrapped;
            unsigned last = i ? index->wrap[i-1].at : 0;
            if (span.start >= last + STRIDE) {
                index->wrap[i].at = span.start;
                index->wrap[i].row = span.number;
                index->wrapped++;
            }
        }
    }
    return span;
}

ciel_text_row_t ciel_doc_row_at(const ciel_document_t *d, unsigned columns, unsigned position)
{
    if (columns)
        return wrapped_row(d, columns, position, ~0u);
    return row_span(d, 0, ciel_doc_line(d, position), ciel_doc_line_start(d, position));
}

ciel_text_row_t ciel_doc_row(const ciel_document_t *d, unsigned columns, unsigned number)
{
    if (columns)
        return wrapped_row(d, columns, d->length, number);
    unsigned at = ciel_doc_line_offset(d, number);
    if (at == d->length)
        return ciel_doc_row_at(d, 0, at);
    return row_span(d, 0, number, at);
}

static bool word(char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
           (ch >= '0' && ch <= '9') || ch == '_' || (uint8_t)ch >= 128;
}

ciel_token_t ciel_doc_c_next(const ciel_document_t *d, unsigned start)
{
    if (start >= d->length)
        return (ciel_token_t){d->length, CIEL_TEXT_NORMAL};
    unsigned at = start + 1, kind = CIEL_TEXT_NORMAL;
    char ch = ciel_doc_byte(d, start), next = ciel_doc_byte(d, at);
    if (ch == '#' || (ch == '/' && next == '/')) {
        kind = ch == '#' ? CIEL_TEXT_DIRECTIVE : CIEL_TEXT_COMMENT;
        at = ciel_doc_line_end(d, at);
    } else if (ch == '/' && next == '*') {
        kind = CIEL_TEXT_COMMENT;
        at++;
        while (at < d->length) {
            if (ciel_doc_byte(d, at++) == '*' && ciel_doc_byte(d, at) == '/') {
                at++;
                break;
            }
        }
    } else if (ch == '"' || ch == '\'') {
        kind = CIEL_TEXT_LITERAL;
        while (at < d->length) {
            char c = ciel_doc_byte(d, at++);
            if (c == ch || c == '\n')
                break;
            if (c == '\\' && at < d->length)
                at++;
        }
    } else if (word(ch)) {
        while (word(ciel_doc_byte(d, at)))
            at++;
        if (ch >= '0' && ch <= '9')
            kind = CIEL_TEXT_LITERAL;
        else {
            static const char *const keywords[] = {
                "auto", "bool", "break", "case", "char", "const", "continue", "default",
                "do", "double", "else", "enum", "extern", "false", "float", "for", "goto",
                "if", "inline", "int", "long", "register", "restrict", "return", "short",
                "signed", "sizeof", "static", "struct", "switch", "true", "typedef", "union",
                "unsigned", "void", "volatile", "while"
            };
            for (unsigned i = 0; i < sizeof(keywords) / sizeof(*keywords); i++)
                if (*keywords[i] == ch && strlen(keywords[i]) == at - start &&
                    ciel_doc_matches(d, start, keywords[i], at - start)) {
                    kind = CIEL_TEXT_KEYWORD;
                    break;
                }
        }
    } else if (ch == ' ' || ch == '\t') {
        while (ciel_doc_byte(d, at) == ' ' || ciel_doc_byte(d, at) == '\t')
            at++;
    }
    return (ciel_token_t){at, kind};
}

ciel_token_t ciel_doc_c_at(const ciel_document_t *d, unsigned position)
{
    ciel_line_index_t *index = d->lines;
    unsigned block = blocks(d, position > d->length ? d->length : position);
    if (block && block > index->lexed)
        block = index->lexed;
    unsigned at = block ? index->token_start[block-1] : 0;
    while (at < d->length) {
        ciel_token_t token = ciel_doc_c_next(d, at);
        /* Remember the start, not the previous end: an edit immediately
         * after a checkpoint can extend a token across that boundary. */
        if (index)
            while (index->lexed < sizeof(index->token_start) / sizeof(index->token_start[0]) &&
                   (index->lexed + 1) * STRIDE <= token.end)
                index->token_start[index->lexed++] = at;
        if (position < token.end)
            return token;
        at = token.end;
    }
    return (ciel_token_t){d->length, CIEL_TEXT_NORMAL};
}
