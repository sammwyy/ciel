#ifndef CIEL_SVGA_FIFO_H
#define CIEL_SVGA_FIFO_H

#include <ciel/gfx/graphics.h>

enum { FIFO_MIN, FIFO_MAX, FIFO_NEXT, FIFO_STOP, FIFO_HEADER_BYTES = 16 };

/* Offsets are in bytes. Reserve the whole batch and leave one word free
 * so the consumer can distinguish full from empty. */
static inline bool svga_fifo_updates(volatile uint32_t *fifo, unsigned size,
                                     const rect_t *areas, size_t count)
{
    unsigned pos = fifo[FIFO_NEXT], stop = fifo[FIFO_STOP];
    if (pos < FIFO_HEADER_BYTES || pos >= size || stop < FIFO_HEADER_BYTES ||
        stop >= size || ((pos | stop | size) & 3))
        return false;
    unsigned room = stop > pos ? stop - pos : (size - pos) + (stop - FIFO_HEADER_BYTES);
    enum { UPDATE = 1, COMMAND_WORDS = 5 };
    if (count > (room - 4) / (COMMAND_WORDS * sizeof(uint32_t)))
        return false;
    for (size_t i = 0; i < count; i++) {
        rect_t r = areas[i];
        const uint32_t words[COMMAND_WORDS] = {UPDATE, r.x, r.y, r.w, r.h};
        for (unsigned j = 0; j < COMMAND_WORDS; j++) {
            fifo[pos / 4] = words[j];
            pos = pos + 4 == size ? FIFO_HEADER_BYTES : pos + 4;
        }
    }
    __atomic_thread_fence(__ATOMIC_RELEASE);
    fifo[FIFO_NEXT] = pos;
    return true;
}

#endif
