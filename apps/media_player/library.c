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

static unsigned le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

static void tag(track_t *t, const char *key, const uint8_t *value, unsigned len)
{
    char *out;
    unsigned cap;
    if (starts(key, "INAM") || starts(key, "TITLE=")) {
        out = t->title;
        cap = sizeof(t->title);
    } else if (starts(key, "IART") || starts(key, "ARTIST=")) {
        out = t->artist;
        cap = sizeof(t->artist);
    } else if (starts(key, "IPRD") || starts(key, "ALBUM=")) {
        out = t->album;
        cap = sizeof(t->album);
    } else if (starts(key, "IGNR") || starts(key, "GENRE=")) {
        out = t->genre;
        cap = sizeof(t->genre);
    } else
        return;
    if (!len || !value[0])
        return;
    unsigned i = 0;
    for (; i < len && i + 1 < cap && value[i]; i++)
        out[i] = value[i] < 32 ? ' ' : value[i];
    out[i] = 0;
}

/* Read tags without opening a second decoder (the Vorbis provider has a
 * single active stream). Limit work even for very large comment packets. */
static void metadata(track_t *t, const char *path)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    static uint8_t buf[2048];
    int n = ciel_read(fd, buf, 44);
    if (n == 44 && !memcmp(buf, "RIFF", 4) && !memcmp(buf + 36, "data", 4)) {
        unsigned rate = le32(buf + 28), bytes = le32(buf + 40);
        if (rate)
            t->seconds = bytes / rate + (bytes % rate > (rate - 1) / 2);
        if (ciel_seek(fd, 44ull + bytes) >= 0 &&
            (n = ciel_read(fd, buf, sizeof(buf))) >= 12 && !memcmp(buf, "LIST", 4) &&
            !memcmp(buf + 8, "INFO", 4)) {
            unsigned size = le32(buf + 4);
            if (size < (unsigned)n - 8)
                n = size + 8;
            for (int i = 12; i + 8 <= n;) {
                unsigned len = le32(buf + i + 4);
                if (len > (unsigned)n - i - 8)
                    break;
                char key[5] = {0};
                memcpy(key, buf + i, 4);
                tag(t, key, buf + i + 8, len);
                i += 8 + len + (len & 1);
            }
        }
    } else if (n == 44 && !memcmp(buf, "OggS", 4)) {
        n = ciel_read(fd, buf, sizeof(buf));
        int i = 0;
        while (i + 15 <= n && memcmp(buf + i, "\3vorbis", 7))
            i++;
        if (i + 15 <= n && le32(buf + i + 7) <= (unsigned)(n - i - 15)) {
            i += 11 + le32(buf + i + 7);
            unsigned left = le32(buf + i);
            i += 4;
            while (left-- && i + 4 <= n) {
                unsigned len = le32(buf + i);
                i += 4;
                if (len > (unsigned)(n - i))
                    break;
                unsigned k = 0;
                while (k < len && k < 7 && buf[i + k] != '=')
                    k++;
                if (k < len && buf[i + k] == '=') {
                    char key[9] = {0};
                    memcpy(key, buf + i, k + 1);
                    tag(t, key, buf + i + k + 1, len - k - 1);
                }
                i += len;
            }
        }
    }
    ciel_close(fd);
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
    ciel_strlcpy(t->title, name, sizeof(t->title));
    if (known)
        t->title[len - (flac ? 5 : 4)] = 0;
    metadata(t, path);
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
    case ARTIST: cmp = strcmp(a->artist, b->artist); break;
    case ALBUM: cmp = strcmp(a->album, b->album); break;
    case GENRE: cmp = strcmp(a->genre, b->genre); break;
    case TIME: cmp = (a->seconds > b->seconds) - (a->seconds < b->seconds); break;
    }
    if (!cmp)
        cmp = strcmp(a->title, b->title);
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
        if (*player.query && !contains(t->title) && !contains(t->artist) &&
            !contains(t->album) && !contains(t->genre) && !contains(t->name))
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

void load_cover(int folder)
{
    static int last = -1;
    if (folder == last)
        return;
    last = folder;
    if (player.cover) {
        ciel_resize_arena(0);
        player.cover = NULL;
    }
    static const char *const names[] = {"cover.jpg", "cover.png", "cover.bmp", "cover.webp"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(*names); i++) {
        char path[CIEL_PATH_MAX];
        if (ciel_path_join(player.folders[folder], names[i], path, sizeof(path)))
            continue;
        int fd = ciel_open(path);
        if (fd < 0)
            continue;
        unsigned max = CIEL_GUI_IMAGE_WIDTH * CIEL_GUI_IMAGE_HEIGHT;
        uint32_t *pixels = ciel_resize_arena(max * 4);
        if (pixels && !ciel_image_decode(read_image, &fd, pixels, max,
                                         &player.image_w, &player.image_h))
            player.cover = pixels;
        ciel_close(fd);
        ciel_resize_arena(player.cover ? player.image_w * player.image_h * 4 : 0);
        if (player.cover)
            break;
    }
}
