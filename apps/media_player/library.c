#include "player.h"
#include <ciel/media.h>
#include <ciel/string.h>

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
    if (player.count == MAX_TRACKS || ciel_path_join(player.folders[folder], name, path, sizeof(path)))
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
    int fd = ciel_opendir(player.folders[folder]);
    if (fd < 0)
        return;
    ciel_dirent_t e;
    while (player.count < MAX_TRACKS && ciel_readdir(fd, &e) == 1)
        if (e.type == CIEL_DIRENT_FILE && e.name[0] != '.')
            add_file(folder, e.name, false);
    ciel_close(fd);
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
    for (int i = 0; i < player.count; i++)
        if (player.tracks[i].folder == folder)
            return i;
    return -1;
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
    else if (player.category == FAVORITES)
        player.tracks[i].favorite = false;
    else {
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

static int read_image(void *context, void *dst, unsigned length)
{
    return ciel_read(*(int *)context, dst, length);
}

static int decode_cover(void *ctx, media_read_fn read, void *source)
{
    (void)ctx;
    unsigned max = CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT;
    uint32_t *pixels = ciel_resize_arena(max * 4);
    if (!pixels || ciel_image_thumbnail(read, source, pixels, max,
                                        &player.image_w, &player.image_h)) {
        player.cover = NULL;
        ciel_resize_arena(0);
        return -1;
    }
    player.cover = pixels;
    ciel_resize_arena(player.image_w * player.image_h * 4);
    return 0;
}

void load_cover(int folder, int track)
{
    ciel_audio_tags_t tags;
    if (player.cover)
        ciel_resize_arena(0);
    player.cover = NULL;
    if (track >= 0)
        ciel_audio_metadata(track, &tags, decode_cover, NULL);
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
        decode_cover(NULL, read_image, &fd);
        ciel_close(fd);
        if (player.cover)
            break;
    }
}
