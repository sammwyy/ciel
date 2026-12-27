#include "player.h"
#include <ciel/media.h>
#include <ciel/string.h>

/* The page-backed arena holds a growing track prefix and only the current
 * cover. Never reserve a full library, or full-resolution artwork, at boot. */
static unsigned slots;
static int scanning = -1, scanning_folder;

static bool reserve_track(void)
{
    if ((unsigned)player.count < slots)
        return true;
    if (slots == MAX_TRACKS)
        return false;
    unsigned next = slots + 16;
    unsigned bytes = player.cover ? player.image_w * player.image_h * 4 : 0;
    track_t *tracks = ciel_resize_arena(next * sizeof(track_t) + bytes);
    if (!tracks)
        return false;
    if (bytes) {
        memmove(tracks + next, player.cover, bytes);
        player.cover = (uint32_t *)(tracks + next);
    }
    player.tracks = tracks;
    slots = next;
    return true;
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
    for (int i = 0; i < player.count; i++)
        if (player.tracks[i].folder == folder && !strcmp(player.tracks[i].name, name))
            return i;
    char path[CIEL_PATH_MAX];
    if (ciel_path_join(player.folders[folder], name, path, sizeof(path)) || !reserve_track())
        return -1;
    track_t *t = &player.tracks[player.count];
    *t = (track_t){.folder = folder};
    ciel_strlcpy(t->name, name, sizeof(t->name));
    int fd = ciel_open(path);
    if (fd >= 0) {
        ciel_audio_metadata(fd, &t->tags, NULL, NULL);
        ciel_close(fd);
    }
    if (!*t->tags.title) {
        ciel_strlcpy(t->tags.title, name, sizeof(t->tags.title));
        if (known && len < sizeof(t->tags.title))
            t->tags.title[len - (flac ? 5 : 4)] = 0;
    }
    return player.count++;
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
    return scanning >= 0;
}

bool scan_next(void)
{
    int before = player.count;
    ciel_dirent_t e;
    for (unsigned i = 0; i < 4 && scanning >= 0; i++) {
        if (player.count == MAX_TRACKS || ciel_readdir(scanning, &e) != 1) {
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
    while (scan_pending() && !scan_next()) {
        for (int i = 0; i < player.count; i++)
            if (player.tracks[i].folder == folder)
                return i;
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
    if (ciel_path(CIEL_APP_DATA, "favorites.m3u8", path, sizeof(path)) ||
        ciel_path_join(player.folders[track->folder], track->name, name, sizeof(name)) ||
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

static int compare(const track_t *a, const track_t *b)
{
    int cmp = 0;
    if (player.category == QUEUE)
        return a->queued > b->queued ? 1 : -1;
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

void rebuild(void)
{
    bool found = false;
    player.shown = 0;
    for (int i = 0; i < player.count; i++) {
        track_t *t = &player.tracks[i];
        if ((player.category == QUEUE && !t->queued) ||
            (player.category == FAVORITES && !t->favorite) ||
            (player.category == FOLDERS && t->folder != player.folder))
            continue;
        if (*player.query && !contains(t->tags.title) && !contains(t->tags.artist) &&
            !contains(t->tags.album) && !contains(t->tags.genre) && !contains(t->name))
            continue;
        int j = player.shown++;
        while (j && compare(&player.tracks[player.rows[j - 1]], t) > 0) {
            player.rows[j] = player.rows[j - 1];
            j--;
        }
        player.rows[j] = i;
        found |= player.selected == i;
    }
    if (!found)
        player.selected = player.shown ? player.rows[0] : -1;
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
    unsigned base = slots * sizeof(track_t);
    unsigned max = CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT;
    if (max > (CIEL_ARENA_MAX - base) / 4)
        max = (CIEL_ARENA_MAX - base) / 4;
    track_t *arena = ciel_resize_arena(base + max * 4);
    uint32_t *pixels = arena ? (uint32_t *)(arena + slots) : NULL;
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
        ciel_resize_arena(slots * sizeof(track_t));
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
