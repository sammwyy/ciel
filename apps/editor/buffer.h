#ifndef EDITOR_BUFFER_H
#define EDITOR_BUFFER_H

/* The gap starts at gap_at. Its width is always capacity - length. */
static char *document;
static unsigned capacity, length, gap_at, cursor, anchor;
static struct {
    unsigned at, removed, added, offset;
} edits[128];
static char history[8192];
static unsigned applied, recorded;

static char byte_at(unsigned index)
{
    return document[index < gap_at ? index : index + capacity - length];
}

static void move_gap(unsigned at)
{
    unsigned width = capacity - length;
    if (at < gap_at)
        memmove(document + at + width, document + at, gap_at - at);
    else if (at > gap_at)
        memmove(document + gap_at, document + gap_at + width, at - gap_at);
    gap_at = at;
}

static bool reserve(unsigned size)
{
    if (size <= capacity)
        return true;
    if (size > CIEL_ARENA_MAX)
        return false;
    unsigned next = (size + 4095) & ~4095u;
    char *grown = ciel_resize_arena(next);
    if (!grown)
        return false;
    document = grown;
    unsigned suffix = length - gap_at;
    if (suffix)
        memmove(document + next - suffix, document + capacity - suffix, suffix);
    capacity = next;
    return true;
}

static void replace_range(unsigned at, unsigned remove, const char *text, unsigned size)
{
    move_gap(at);
    length -= remove;
    if (size)
        memcpy(document + at, text, size);
    length += size;
    cursor = anchor = gap_at = at + size;
}

static bool edit(unsigned at, unsigned remove, const char *text, unsigned size)
{
    if (size > CIEL_ARENA_MAX - (length - remove) || !reserve(length - remove + size))
        return false;
    unsigned bytes = remove + size;
    if (bytes > sizeof(history)) {
        applied = recorded = 0;
    } else {
        unsigned used = applied ? edits[applied - 1].offset + edits[applied - 1].removed +
                                  edits[applied - 1].added : 0;
        unsigned drop = 0, skip = 0;
        while (applied - drop >= sizeof(edits) / sizeof(*edits) ||
               used - skip + bytes > sizeof(history)) {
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
        edits[applied++] = (typeof(edits[0])){at, remove, size, used};
        recorded = applied;
        for (unsigned i = 0; i < remove; i++)
            history[used++] = byte_at(at + i);
        if (size)
            memcpy(history + used, text, size);
    }
    replace_range(at, remove, text, size);
    return true;
}

static bool replay(bool redo)
{
    if (redo ? applied == recorded : !applied)
        return false;
    typeof(edits[0]) e = edits[redo ? applied++ : --applied];
    replace_range(e.at, redo ? e.removed : e.added,
                  history + e.offset + (redo ? e.removed : 0),
                  redo ? e.added : e.removed);
    return true;
}
#endif
