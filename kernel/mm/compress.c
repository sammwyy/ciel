#include <ciel/mm/compress.h>
#include <ciel/mm/memory.h>
#include <ciel/lib/string.h>

#ifdef CIEL_ZRAM
/* The BSP owns the pool. Each group of four slots reuses the first
 * victim's frame, so eviction never has to allocate under pressure. */
typedef struct {
    uint16_t lengths[169];
    uint32_t values[169];
} packed_page_t;

typedef struct pool {
    struct pool *next;
    unsigned mask;
    packed_page_t slot[4];
} pool_t;
_Static_assert(sizeof(pool_t) <= PAGE_SIZE, "compression pool frame");

static pool_t *pools;
static unsigned count;

uintptr_t compressed_store(void *frame)
{
    const uint32_t *data = frame;
    packed_page_t tmp;
    unsigned runs = 0;
    for (unsigned i = 0; i < PAGE_SIZE / 4;) {
        if (runs == 169)
            return 0;
        unsigned start = i++;
        while (i < PAGE_SIZE / 4 && data[i] == data[start])
            i++;
        tmp.lengths[runs] = i - start;
        tmp.values[runs++] = data[start];
    }
    pool_t *p = pools;
    while (p && p->mask == 15)
        p = p->next;
    if (!p) {
        if (count >= 64 || (count + 1) * PAGE_SIZE > pmm_total_bytes() / 32)
            return 0;
        p = frame;
        p->next = pools;
        p->mask = 0;
        pools = p;
        count++;
    } else
        pmm_free_frame(frame);
    unsigned index = __builtin_ctz(~p->mask);
    p->mask |= 1u << index;
    memcpy(p->slot[index].lengths, tmp.lengths, runs * sizeof(uint16_t));
    memcpy(p->slot[index].values, tmp.values, runs * sizeof(uint32_t));
    return (uintptr_t)p | index;
}

void compressed_drop(uintptr_t token)
{
    pool_t *p = (pool_t *)(token & ~3u);
    p->mask &= ~(1u << (token & 3));
    if (!p->mask) {
        pool_t **link = &pools;
        while (*link != p)
            link = &(*link)->next;
        *link = p->next;
        count--;
        pmm_free_frame(p);
    }
}

void compressed_load(uintptr_t token, void *frame)
{
    pool_t *p = (pool_t *)(token & ~3u);
    packed_page_t *s = p->slot + (token & 3);
    uint32_t *out = frame;
    for (unsigned run = 0, i = 0; i < PAGE_SIZE / 4; run++)
        for (unsigned n = s->lengths[run]; n; n--)
            out[i++] = s->values[run];
    compressed_drop(token);
}
#endif
