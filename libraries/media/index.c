#include <ciel/api.h>
#include <ciel/media.h>
#include <ciel/string.h>

int ciel_track_valid(const ciel_track_record_t *r)
{
    if (!r || !*r->name || r->name[sizeof(r->name)-1] || strchr(r->name, '/') ||
        !strcmp(r->name, ".") || !strcmp(r->name, ".."))
        return 0;
    const ciel_audio_tags_t *t = &r->tags;
    return !t->title[sizeof(t->title)-1] && !t->artist[sizeof(t->artist)-1] &&
           !t->album[sizeof(t->album)-1] && !t->genre[sizeof(t->genre)-1] &&
           !t->date[sizeof(t->date)-1] && !t->track[sizeof(t->track)-1];
}

static int write_all(int fd, const void *data, unsigned bytes)
{
    const char *p = data;
    while (bytes) {
        int n = ciel_write(fd, p, bytes);
        if (n <= 0)
            return -1;
        p += n;
        bytes -= n;
    }
    return 0;
}

int ciel_track_append(ciel_track_index_t *index, const ciel_track_record_t *record, const char *scratch)
{
    if (!index || !ciel_track_valid(record) || index->count >= INT32_MAX / sizeof(*record))
        return -1;
    unsigned id = index->count, slot = id % CIEL_TRACK_CACHE;
    if (id == CIEL_TRACK_CACHE && !index->backing) {
        if (!scratch || !*scratch)
            return -1;
        int fd = ciel_open_flags(scratch, CIEL_O_RDWR | CIEL_O_STAGED);
        if (fd < 0)
            return -1;
        if (write_all(fd, index->entries, sizeof(index->entries))) {
            ciel_close(fd);
            return -1;
        }
        index->backing = fd;
    }
    if (index->backing && (ciel_seek(index->backing, id * sizeof(*record)) < 0 ||
                           write_all(index->backing, record, sizeof(*record))))
        return -1;
    index->entries[slot] = *record;
    index->keys[slot] = id + 1;
    index->count++;
    return id;
}

const ciel_track_record_t *ciel_track_get(ciel_track_index_t *index, unsigned id)
{
    if (!index || id >= index->count)
        return NULL;
    unsigned slot = id % CIEL_TRACK_CACHE;
    ciel_track_record_t *record = &index->entries[slot];
    if (index->keys[slot] != id + 1) {
        index->keys[slot] = 0;
        if (!index->backing || ciel_seek(index->backing, id * sizeof(*record)) < 0 ||
            ciel_read(index->backing, record, sizeof(*record)) != sizeof(*record) ||
            !ciel_track_valid(record))
            return NULL;
        index->keys[slot] = id + 1;
    }
    return record;
}

void ciel_track_close(ciel_track_index_t *index)
{
    if (index && index->backing)
        ciel_close(index->backing);
    if (index)
        memset(index, 0, sizeof(*index));
}
