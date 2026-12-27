#include "player.h"
#include <ciel/media.h>
#include <ciel/string.h>

/* Arena layout: bounded tag cache, compact references, row order, cover. */
static ciel_track_index_t *index;
static char scratch[CIEL_PATH_MAX];
static unsigned slots;
static int scanning = -1, scanning_folder;
static int saved = -1;
static char library[CIEL_PATH_MAX];
static unsigned remaining, saved_folders;
static bool incomplete;

static unsigned base_size(unsigned count)
{
    return sizeof(*index) + count * (sizeof(track_t) + sizeof(*player.rows));
}

static bool reserve_track(void)
{
    if ((unsigned)player.count < slots)
        return true;
    if (slots == MAX_TRACKS)
        return false;
    unsigned next = slots + 16;
    unsigned bytes = player.cover ? player.image_w * player.image_h * 4 : 0;
    ciel_track_index_t *arena = ciel_resize_arena(base_size(next) + bytes);
    if (!arena)
        return false;
    index = arena;
    track_t *tracks = (track_t *)(index + 1);
    if (bytes) {
        void *cover = (char *)arena + base_size(next);
        memmove(cover, player.cover, bytes);
        player.cover = cover;
    }
    if (player.shown)
        memmove(tracks + next, player.rows, player.shown * sizeof(*player.rows));
    player.rows = (uint16_t *)(tracks + next);
    player.tracks = tracks;
    slots = next;
    return true;
}

const ciel_track_record_t *track_record(int i)
{
    static const ciel_track_record_t missing = {.tags.title = "Index unavailable"};
    const ciel_track_record_t *r = ciel_track_get(index, player.tracks[i].record);
    if (r && r->folder == player.tracks[i].folder)
        return r;
    player.notice = "Index unavailable";
    return &missing;
}

static uint16_t name_hash(const char *name)
{
    unsigned hash = 5381;
    while (*name)
        hash = hash * 33 + (unsigned char)*name++;
    return hash;
}

static int lookup(int folder, const char *name)
{
    uint16_t hash = name_hash(name);
    for (int i = 0; i < player.count; i++)
        if (player.tracks[i].folder == folder && player.tracks[i].hash == hash &&
            !strcmp(track_record(i)->name, name))
            return i;
    return -1;
}

static int append(const ciel_track_record_t *r)
{
    if (!reserve_track() || index->count > UINT16_MAX) {
        incomplete = true;
        player.notice = "Library full";
        return -1;
    }
    int id = ciel_track_append(index, r, scratch);
    if (id < 0) {
        incomplete = true;
        player.notice = "Cannot grow music index";
        return -1;
    }
    player.tracks[player.count] = (track_t){.record = id, .folder = r->folder, .hash = name_hash(r->name)};
    return player.count++;
}

typedef struct {
    char magic[8];
    unsigned record_size, folders, tracks;
} header_t;

static void restore_batch(void)
{
    for (int n = 0; n < 16 && remaining; n++) {
        ciel_track_record_t r;
        if (ciel_read(saved, &r, sizeof(r)) != sizeof(r) || !ciel_track_valid(&r) ||
            r.folder >= saved_folders || ciel_file_current(library, saved) != 1 ||
            (lookup(r.folder, r.name) < 0 && append(&r) < 0)) {
            incomplete = true;
            remaining = 0;
            player.notice = "Incomplete index";
            break;
        }
        remaining--;
    }
}

static bool private_path(unsigned kind, const char *prefix, char *out)
{
    char name[48];
    unsigned n = ciel_strlcpy(name, prefix, sizeof(name));
    ciel_u32(name + n, ciel_getpid());
    return !ciel_path(kind, name, out, CIEL_PATH_MAX);
}

void open_library(bool restore)
{
    private_path(CIEL_APP_CACHE, "tracks-", scratch);
    if (ciel_path(CIEL_APP_DATA, "library.idx", library, sizeof(library)))
        return;
    saved = ciel_open(library);
    if (saved == CIEL_ERR_NOT_FOUND)
        saved = -1;
    if (!restore || saved < 0)
        return;
    header_t h;
    uint64_t bytes;
    if (ciel_file_size(saved, &bytes) || ciel_read(saved, &h, sizeof(h)) != sizeof(h) ||
        memcmp(h.magic, "CielLib", 8) || h.record_size != sizeof(ciel_track_record_t) ||
        h.folders > MAX_FOLDERS || h.tracks > MAX_TRACKS ||
        bytes != sizeof(h) + h.folders * CIEL_PATH_MAX + h.tracks * h.record_size)
        goto invalid;
    for (unsigned i = 0; i < h.folders; i++) {
        char *dir = player.folders[i], normalized[CIEL_PATH_MAX];
        if (ciel_read(saved, dir, CIEL_PATH_MAX) != CIEL_PATH_MAX || dir[0] != '/' ||
            dir[CIEL_PATH_MAX-1] || ciel_path_join("/", dir, normalized, sizeof(normalized)) ||
            strcmp(dir, normalized))
            goto invalid;
        for (unsigned j = 0; j < i; j++)
            if (!strcmp(dir, player.folders[j]))
                goto invalid;
    }
    saved_folders = player.folder_count = h.folders;
    remaining = h.tracks;
    restore_batch();
    return;
invalid:
    memset(player.folders, 0, sizeof(player.folders));
    incomplete = true;
    player.notice = "Invalid index";
}

bool save_library(void)
{
    char temp[CIEL_PATH_MAX];
    if (scan_pending() || incomplete || saved < -1 || !*library ||
        ciel_file_current(library, saved) != 1 ||
        !private_path(CIEL_APP_DATA, ".library-", temp))
        return false;
    int out = ciel_open_flags(temp, CIEL_O_WRONLY | CIEL_O_STAGED);
    if (out < 0)
        return false;
    header_t h = {"CielLib", sizeof(ciel_track_record_t), player.folder_count, player.count};
    if (ciel_write(out, &h, sizeof(h)) != sizeof(h))
        goto failed;
    for (int i = 0; i < player.folder_count; i++)
        if (ciel_write(out, player.folders[i], CIEL_PATH_MAX) != CIEL_PATH_MAX)
            goto failed;
    for (int i = 0; i < player.count; i++) {
        const ciel_track_record_t *r = track_record(i);
        if (!*r->name || ciel_write(out, r, sizeof(*r)) != sizeof(*r))
            goto failed;
    }
    if (ciel_publish_file(library, saved, out))
        goto failed;
    if (saved < 0)
        saved = ciel_open(library);
    return saved >= 0 && !ciel_sync();
failed:
    ciel_close(out);
    return false;
}

void close_library(void)
{
    if (saved >= 0)
        ciel_close(saved);
    ciel_track_close(index);
}

const char *filename(const char *path)
{
    const char *last = path;
    for (const char *at = path; *at; at++)
        if (*at == '/')
            last = at + 1;
    return last;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static bool starts(const char *s, const char *prefix)
{
    while (*prefix)
        if (lower(*s++) != lower(*prefix++))
            return false;
    return true;
}

static bool contains(const char *s)
{
    for (; *s; s++)
        if (starts(s, player.query))
            return true;
    return false;
}

static int add_file(int folder, const char *name, bool direct)
{
    unsigned len = strlen(name);
    bool flac = len > 5 && starts(name + len - 5, ".flac");
    bool known = flac || (len > 4 && (starts(name + len - 4, ".wav") ||
                starts(name + len - 4, ".ogg") || starts(name + len - 4, ".mp3")));
    if (!direct && !known)
        return -1;
    int existing = lookup(folder, name);
    if (existing >= 0)
        return existing;
    char path[CIEL_PATH_MAX];
    if (ciel_path_join(player.folders[folder], name, path, sizeof(path)))
        return -1;
    ciel_track_record_t t = {.folder = folder};
    ciel_strlcpy(t.name, name, sizeof(t.name));
    int fd = ciel_open(path);
    if (fd >= 0) {
        ciel_audio_metadata(fd, &t.tags, NULL, NULL);
        ciel_close(fd);
    }
    if (!*t.tags.title) {
        ciel_strlcpy(t.tags.title, name, sizeof(t.tags.title));
        if (known && len < sizeof(t.tags.title))
            t.tags.title[len - (flac ? 5 : 4)] = 0;
    }
    return append(&t);
}

void scan_folder(int folder)
{
    if (scanning >= 0)
        ciel_close(scanning);
    scanning_folder = folder;
    scanning = ciel_opendir(player.folders[folder]);
}

bool scan_pending(void)
{
    return scanning >= 0 || remaining;
}

bool scan_next(void)
{
    int before = player.count;
    if (remaining) {
        restore_batch();
        return player.count != before;
    }
    ciel_dirent_t e;
    for (unsigned i = 0; i < 8 && scanning >= 0; i++) {
        int found = ciel_readdir(scanning, &e);
        if (found != 1 || player.count == MAX_TRACKS) {
            if (found != 0) {
                incomplete = true;
                player.notice = found < 0 ? "Scan failed" : "Library full";
            }
            ciel_close(scanning);
            scanning = -1;
            break;
        }
        if (e.type == CIEL_DIRENT_FILE && e.name[0] != '.')
            add_file(scanning_folder, e.name, false);
    }
    return player.count != before;
}

int add_path(const char *path, bool direct)
{
    ciel_dirent_t e;
    if (ciel_stat(path, &e) != 1)
        return -1;
    char dir[CIEL_PATH_MAX];
    ciel_strlcpy(dir, path, sizeof(dir));
    const char *name = filename(path);
    if (e.type == CIEL_DIRENT_FILE)
        dir[name - path > 1 ? name - path - 1 : 1] = 0;
    int folder = 0;
    while (folder < player.folder_count && strcmp(dir, player.folders[folder]))
        folder++;
    if (folder == MAX_FOLDERS)
        return -1;
    if (folder == player.folder_count)
        ciel_strlcpy(player.folders[player.folder_count++], dir, CIEL_PATH_MAX);
    if (e.type == CIEL_DIRENT_FILE)
        return add_file(folder, name, direct);
    scan_folder(folder);
    while (scanning >= 0) {
        for (int i = 0; i < player.count; i++)
            if (player.tracks[i].folder == folder)
                return i;
        if (remaining)
            return -1;
        scan_next();
    }
    for (int i = 0; i < player.count; i++)
        if (player.tracks[i].folder == folder)
            return i;
    return -1;
}

typedef struct {
    unsigned *queue;
    int first;
} import_t;

static int import_track(void *ctx, const char *path)
{
    import_t *list = ctx;
    ciel_dirent_t e;
    if (ciel_stat(path, &e) == 1 && e.type == CIEL_DIRENT_FILE) {
        int i = add_path(path, false);
        if (i >= 0) {
            if (!list)
                player.tracks[i].favorite = true;
            else if (list->first < 0)
                list->first = i;
            else if (i != list->first && !player.tracks[i].queued)
                player.tracks[i].queued = ++*list->queue;
        }
    }
    return player.count == MAX_TRACKS;
}

int add_selection(const char *path, bool direct, unsigned *queue)
{
    unsigned n = strlen(path);
    bool pls = n > 4 && starts(path + n - 4, ".pls");
    if (!pls && !(n > 4 && starts(path + n - 4, ".m3u")) &&
        !(n > 5 && starts(path + n - 5, ".m3u8")))
        return add_path(path, direct);
    char dir[CIEL_PATH_MAX];
    ciel_strlcpy(dir, path, sizeof(dir));
    unsigned prefix = filename(path) - path;
    dir[prefix > 1 ? prefix - 1 : 1] = 0;
    int fd = ciel_open(path);
    if (fd < 0)
        return -1;
    import_t list = {queue, -1};
    if (ciel_playlist_read(fd, dir, pls, import_track, &list) < 0)
        player.notice = "Incomplete playlist";
    ciel_close(fd);
    return list.first;
}

void restore_favorites(void)
{
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_APP_DATA, "favorites.m3u8", path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd >= 0) {
        ciel_playlist_read(fd, "/", 0, import_track, NULL);
        ciel_close(fd);
    }
}

bool toggle_favorite(track_t *track)
{
    char path[CIEL_PATH_MAX], name[CIEL_PATH_MAX];
    const char *leaf = track_record(track - player.tracks)->name;
    if (!*leaf || ciel_path(CIEL_APP_DATA, "favorites.m3u8", path, sizeof(path)) ||
        ciel_path_join(player.folders[track->folder], leaf, name, sizeof(name)) ||
        strchr(name, '\n') || strchr(name, '\r'))
        return false;
    int fd = ciel_open(path);
    uint64_t bytes = 0;
    unsigned len = strlen(name);
    if (fd < 0 && fd != CIEL_ERR_NOT_FOUND)
        return false;
    bool ok = false;
    if (fd >= 0 && (ciel_file_size(fd, &bytes) || bytes > CIEL_SHARED_MAX))
        goto done;
    unsigned cap = bytes + len + 1;
    int region = ciel_shared_create(cap > CIEL_SHARED_MAX ? CIEL_SHARED_MAX : cap);
    if (region < 0)
        goto done;
    char *data = ciel_shared_map(region, CIEL_MAP_READ | CIEL_MAP_WRITE);
    ciel_close(region);
    if (!data)
        goto done;
    unsigned used = 0;
    while (used < bytes) {
        int n = ciel_read(fd, data + used, bytes - used);
        if (n <= 0)
            goto unmap;
        used += n;
    }
    /* Preserve offline tracks and edits from other player windows. */
    unsigned out = 0;
    for (unsigned at = 0; at < used;) {
        unsigned end = at;
        while (end < used && data[end] != '\n')
            end++;
        if (end == used)
            goto unmap;
        if (end - at != len || memcmp(data + at, name, len)) {
            memmove(data + out, data + at, end - at + 1);
            out += end - at + 1;
        }
        at = end + 1;
    }
    if (!track->favorite) {
        if (out + len + 1 > CIEL_SHARED_MAX)
            goto unmap;
        memcpy(data + out, name, len);
        out += len;
        data[out++] = '\n';
    }
    ok = !ciel_replace_file(path, fd < 0 ? -1 : fd, data, out);
    if (ok)
        track->favorite = !track->favorite;
unmap:
    ciel_shared_unmap(data);
done:
    if (fd >= 0)
        ciel_close(fd);
    return ok;
}

static int compare(int id, int target, const ciel_track_record_t *b)
{
    int cmp = 0;
    if (player.category == QUEUE)
        return player.tracks[id].queued > player.tracks[target].queued ? 1 : -1;
    const ciel_track_record_t *a = track_record(id);
    switch (player.sort) {
    case ARTIST: cmp = strcmp(a->tags.artist, b->tags.artist); break;
    case ALBUM: cmp = strcmp(a->tags.album, b->tags.album); break;
    case GENRE: cmp = strcmp(a->tags.genre, b->tags.genre); break;
    case TIME: cmp = (a->tags.seconds > b->tags.seconds) - (a->tags.seconds < b->tags.seconds); break;
    }
    if (!cmp)
        cmp = strcmp(a->tags.title, b->tags.title);
    return player.descending ? -cmp : cmp;
}

void extend_rows(int from)
{
    bool found = from && player.selected >= 0;
    for (int i = from; i < player.count; i++) {
        track_t *t = &player.tracks[i];
        if ((player.category == QUEUE && !t->queued) ||
            (player.category == FAVORITES && !t->favorite) ||
            (player.category == FOLDERS && t->folder != player.folder))
            continue;
        /* Binary search can evict this cache slot, so retain the key. */
        ciel_track_record_t key = *track_record(i);
        if (*player.query && !contains(key.tags.title) && !contains(key.tags.artist) &&
            !contains(key.tags.album) && !contains(key.tags.genre) && !contains(key.name))
            continue;
        int j = 0, end = player.shown;
        if (end && compare(player.rows[end - 1], i, &key) <= 0)
            j = end;
        while (j < end) {
            int mid = (j + end) / 2;
            if (compare(player.rows[mid], i, &key) > 0)
                end = mid;
            else
                j = mid + 1;
        }
        memmove(player.rows + j + 1, player.rows + j, (player.shown - j) * sizeof(*player.rows));
        player.shown++;
        player.rows[j] = i;
        found |= player.selected == i;
    }
    if (!found)
        player.selected = player.shown ? player.rows[0] : -1;
}

void rebuild(void)
{
    player.shown = 0;
    extend_rows(0);
    player.scroll = 0;
}

void remove_track(void)
{
    int i = player.selected;
    if (i < 0)
        return;
    if (player.category == QUEUE)
        player.tracks[i].queued = 0;
    else if (player.category == FAVORITES) {
        if (!toggle_favorite(&player.tracks[i]))
            player.notice = "Cannot update favorites";
    } else {
        if (i == player.current) {
            close_track();
            player.current = -1;
            player.played_frames = player.total_frames = 0;
            player.finished = true;
            player.error = NULL;
        } else if (player.current > i)
            player.current--;
        player.count--;
        memmove(player.tracks + i, player.tracks + i + 1,
                (player.count - i) * sizeof(track_t));
    }
    rebuild();
}

static int decode_cover(void *ctx, media_read_fn read, void *source)
{
    unsigned base = base_size(slots);
    unsigned max = CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT;
    if (max > (CIEL_ARENA_MAX - base) / 4)
        max = (CIEL_ARENA_MAX - base) / 4;
    char *arena = ciel_resize_arena(base + max * 4);
    uint32_t *pixels = arena ? (uint32_t *)(arena + base) : NULL;
    int result = -1;
    if (pixels && read)
        result = ciel_image_thumbnail(read, source, pixels, max, &player.image_w, &player.image_h);
    else if (pixels)
        result = ciel_image_preview(*(int *)ctx, pixels, max, &player.image_w, &player.image_h);
    if (result) {
        player.cover = NULL;
        ciel_resize_arena(base);
        return -1;
    }
    player.cover = pixels;
    ciel_resize_arena(base + player.image_w * player.image_h * 4);
    return 0;
}

void load_cover(int folder, int track)
{
    ciel_audio_tags_t tags;
    if (player.cover)
        ciel_resize_arena(base_size(slots));
    player.cover = NULL;
    player.levels = (ciel_replaygain_t){0};
    if (track >= 0)
        ciel_audio_metadata_replaygain(track, &tags, decode_cover, NULL, &player.levels);
    player.gain_db = ciel_replaygain_db(&player.levels, player.replaygain);
    if (player.cover)
        return;
    static const char *const names[] = {"cover.jpg", "cover.png", "cover.bmp", "cover.webp"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++) {
        char path[CIEL_PATH_MAX];
        if (ciel_path_join(player.folders[folder], names[i], path, sizeof(path)))
            continue;
        int fd = ciel_open(path);
        if (fd < 0)
            continue;
        decode_cover(&fd, NULL, NULL);
        ciel_close(fd);
        if (player.cover)
            break;
    }
}
