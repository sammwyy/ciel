#ifndef CIEL_RTL_RING_H
#define CIEL_RTL_RING_H

#include <ciel/kernel.h>
#include <ciel/lib/string.h>

/* RTL8169/8168 use 16-byte descriptors, with ownership in the first word.
 * Keep CPU buffer addresses out of the descriptor readback path. */
enum {
    RTL_BUFFER = 2048, RTL_TX = 4, RTL_RX = 16,
    OWN = 1u << 31, END = 1u << 30, FIRST = 1u << 29, LAST = 1u << 28,
    RX_ERROR = 1u << 21
};

typedef struct {
    uint32_t flags, options, low, high;
} rtl_desc_t;

static inline void rtl_release(rtl_desc_t *d, unsigned flags)
{
    d->options = 0;
    __atomic_store_n(&d->flags, OWN | flags, __ATOMIC_RELEASE);
}

static inline bool rtl_transmit(rtl_desc_t *ring, unsigned *pos, uint8_t *buffers,
                                const void *data, size_t length)
{
    rtl_desc_t *d = &ring[*pos];
    if (!length || length > 1518 || (__atomic_load_n(&d->flags, __ATOMIC_ACQUIRE) & OWN))
        return false;
    uint8_t *p = buffers + *pos * RTL_BUFFER;
    memcpy(p, data, length);
    if (length < 60)
        memset(p + length, 0, 60 - length);
    rtl_release(d, FIRST | LAST | (*pos == RTL_TX - 1 ? END : 0) | MAX(length, 60u));
    *pos = (*pos + 1) % RTL_TX;
    return true;
}

static inline size_t rtl_receive(rtl_desc_t *ring, unsigned *pos, const uint8_t *buffers,
                                 void *data, size_t capacity)
{
    for (unsigned i = 0; i < RTL_RX; i++) {
        rtl_desc_t *d = &ring[*pos];
        unsigned status = __atomic_load_n(&d->flags, __ATOMIC_ACQUIRE);
        if (status & OWN)
            break;
        unsigned n = status & 0x3fff;
        bool ok = (status & (RX_ERROR | FIRST | LAST)) == (FIRST | LAST) &&
                  n >= 18 && n <= 1522 && n - 4 <= capacity;
        if (ok)
            memcpy(data, buffers + *pos * RTL_BUFFER, n - 4); /* omit FCS */
        rtl_release(d, RTL_BUFFER | (*pos == RTL_RX - 1 ? END : 0));
        *pos = (*pos + 1) % RTL_RX;
        if (ok)
            return n - 4;
    }
    return 0;
}

#endif
