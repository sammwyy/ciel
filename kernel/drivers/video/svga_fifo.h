#ifndef CIEL_SVGA_FIFO_H
#define CIEL_SVGA_FIFO_H

#include <ciel/gfx/graphics.h>

enum { FIFO_MIN, FIFO_MAX, FIFO_NEXT, FIFO_STOP, FIFO_HEADER_BYTES = 16 };

/* Offsets are in bytes. Reserve the whole batch and leave one word free
 * so the consumer can distinguish full from empty. */
static inline bool svga_fifo_room(volatile uint32_t *fifo, unsigned size, unsigned pos, size_t words)
{
    unsigned stop = fifo[FIFO_STOP];
    if (pos < FIFO_HEADER_BYTES || pos >= size || stop < FIFO_HEADER_BYTES ||
        stop >= size || ((pos | stop | size) & 3))
        return false;
    unsigned room = stop > pos ? stop - pos : (size - pos) + (stop - FIFO_HEADER_BYTES);
    return words < room / 4;
}

static inline unsigned svga_emit(volatile uint32_t *fifo, unsigned size, unsigned pos,
                                 const uint32_t *words, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        fifo[pos / 4] = words[i];
        pos = pos + 4 == size ? FIFO_HEADER_BYTES : pos + 4;
    }
    return pos;
}

static inline void svga_publish(volatile uint32_t *fifo, unsigned pos)
{
    __atomic_thread_fence(__ATOMIC_RELEASE);
    fifo[FIFO_NEXT] = pos;
}

static inline bool svga_fifo_updates(volatile uint32_t *fifo, unsigned size,
                                     const rect_t *areas, size_t count)
{
    unsigned pos = fifo[FIFO_NEXT];
    if (count > size / 20 || !svga_fifo_room(fifo, size, pos, count * 5))
        return false;
    for (size_t i = 0; i < count; i++) {
        rect_t r = areas[i];
        const uint32_t words[] = {1, r.x, r.y, r.w, r.h};
        pos = svga_emit(fifo, size, pos, words, ARRAY_SIZE(words));
    }
    svga_publish(fifo, pos);
    return true;
}

static inline bool svga_fifo_rect(volatile uint32_t *fifo, unsigned size, rect_t dst,
                                  const rect_t *src, color_t color)
{
    const uint32_t fill[] = {2, color, dst.x, dst.y, dst.w, dst.h};
    const uint32_t copy[] = {3, src ? src->x : 0, src ? src->y : 0, dst.x, dst.y, dst.w, dst.h};
    unsigned n = src ? ARRAY_SIZE(copy) : ARRAY_SIZE(fill);
    unsigned pos = fifo[FIFO_NEXT];
    if (!svga_fifo_room(fifo, size, pos, n))
        return false;
    svga_publish(fifo, svga_emit(fifo, size, pos, src ? copy : fill, n));
    return true;
}

#endif
