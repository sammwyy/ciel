#include <ciel/api.h>
#include <ciel/document.h>
#include <ciel/string.h>

static void relocate(ciel_document_pool_t *pool, char *base)
{
    for (ciel_document_slot_t *s = pool->first; s; s = s->next) {
        s->document->data = s->document->capacity ? base : NULL;
        if (s->document->capacity)
            base += s->document->capacity;
    }
}

static char *grow(void *context, unsigned *size)
{
    ciel_document_slot_t *slot = context;
    ciel_document_pool_t *pool = slot->pool;
    unsigned old = slot->document->capacity;
    if (*size > CIEL_ARENA_MAX - pool->used + old)
        return NULL;
    *size = (*size + 4095) & ~4095u;
    unsigned extra = *size - old, at = 0;
    for (ciel_document_slot_t *s = pool->first; s != slot; s = s->next)
        at += s->document->capacity;
    char *base = ciel_resize_arena(pool->used + extra);
    if (!base)
        return NULL;
    memmove(base + at + *size, base + at + old, pool->used - at - old);
    pool->used += extra;
    /* reserve() still needs the old capacity to move the gap suffix. */
    slot->document->capacity = *size;
    relocate(pool, base);
    slot->document->capacity = old;
    return base + at;
}

void ciel_doc_attach(ciel_document_pool_t *pool, ciel_document_slot_t *slot, ciel_document_t *doc)
{
    *slot = (ciel_document_slot_t){pool->first, pool, doc};
    pool->first = slot;
    doc->grow = grow;
    doc->context = slot;
}

void ciel_doc_detach(ciel_document_slot_t *slot)
{
    ciel_document_pool_t *pool = slot->pool;
    ciel_document_slot_t **link = &pool->first;
    unsigned at = 0;
    while (*link != slot) {
        at += (*link)->document->capacity;
        link = &(*link)->next;
    }
    *link = slot->next;
    ciel_document_t *d = slot->document;
    if (d->capacity) {
        memmove(d->data, d->data + d->capacity, pool->used - at - d->capacity);
        pool->used -= d->capacity;
        relocate(pool, ciel_resize_arena(pool->used));
    }
    *slot = (ciel_document_slot_t){0};
    *d = (ciel_document_t){0};
}
