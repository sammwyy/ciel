#include "player.h"
#include <ciel/string.h>

enum { INK = 0x10151e, EDGE = 0x899db9, WHITE = 0xffffff, PALE = 0xdbe4f1 };

int side_width(int w)
{
    return w < 455 ? 0 : w < 660 ? 142 : 180;
}

int visible_rows(int h)
{
    return h > LIST_Y + FOOT + ROW ? (h - LIST_Y - FOOT) / ROW : 1;
}

int column(int w, int col)
{
    int x = side_width(w), end = w - 17, room = end - x - 64;
    if (col == TITLE)
        return x;
    if (col == ARTIST && room >= 220)
        return x + room * (room >= 410 ? 41 : room >= 320 ? 38 : 60) / 100;
    if (col == ALBUM && room >= 320)
        return x + room * (room >= 410 ? 69 : 62) / 100;
    return end - 64;
}

int sidebar_y(int index)
{
    return BAR + 39 + index * 24 + (index == FAVORITES && player.category != FOLDERS ? 15 : 0);
}

static void time_text(char out[16], unsigned seconds)
{
    unsigned mins = seconds / 60;
    out[0] = '0';
    ciel_u32(out + (mins < 10), mins);
    int n = strlen(out);
    out[n++] = ':';
    out[n++] = '0' + seconds / 10 % 6;
    out[n++] = '0' + seconds % 10;
    out[n] = 0;
}

static void cover(ciel_canvas_t *c, int x, int y, int size)
{
    ciel_canvas_frame(c, x - 1, y - 1, size + 2, size + 2, WHITE);
    if (player.current >= 0 && player.cover)
        ciel_canvas_image(c, x, y, size, size, player.cover, player.image_w, player.image_h);
    else {
        ciel_canvas_gradient(c, x, y, size, size, 0x315e9c, 0x98bfe5);
        ciel_canvas_icon(c, "music", x + size / 2 - 24, y + size / 2 - 24, 48);
    }
}

static void sidebar(ciel_canvas_t *c, int side, int bottom)
{
    static const char *const names[] = {"All tracks", "Artists", "Albums", "Genres", "Play queue", "Favorites"};
    static const char *const icons[] = {"music", "user", "audio_file", "menu_folder", "play", "star"};
    bool folders = player.category == FOLDERS;
    ciel_canvas_gradient(c, 0, BAR, side, bottom - BAR, 0xe2e9f4, 0xd1ddec);
    ciel_canvas_frame(c, 0, BAR, side, bottom - BAR, EDGE);
    for (int i = 0; i < 2; i++) {
        int x = 3 + i * (side / 2 - 2);
        bool active = folders == (i != 0);
        ciel_canvas_button(c, x, BAR + 6, side / 2 - 3, 24, i ? "Folders" : "Library", active);
        if (active)
            ciel_canvas_fill(c, x + 1, BAR + 29, side / 2 - 5, 1, PALE);
    }
    int y = BAR + 38, count = folders ? player.folder_count : FOLDERS;
    for (int i = 0; i < count; i++) {
        y = sidebar_y(i);
        if (y + 24 > bottom)
            return;
        if (i == FAVORITES && !folders)
            ciel_canvas_fill(c, 9, y - 8, side - 18, 1, EDGE);
        if (i == (folders ? player.folder : player.category)) {
            ciel_canvas_gradient(c, 6, y, side - 12, 23, 0xf3f7fd, 0xc6d6ed);
            ciel_canvas_frame(c, 6, y, side - 12, 23, EDGE);
        }
        const char *name = folders ? filename(player.folders[i]) : names[i];
        ciel_canvas_icon(c, folders ? "folder" : icons[i], 12, y + 4, 16);
        ciel_canvas_text(c, 34, y + 4, side - 40, *name ? name : "/", INK);
    }
    if (player.current < 0)
        return;
    int size = bottom - y - 82;
    if (size > side - 24)
        size = side - 24;
    if (size < 48) {
        if (bottom - y >= 82) {
            ciel_canvas_fill(c, 8, bottom - 56, side - 16, 1, EDGE);
            cover(c, (side - 46) / 2, bottom - 51, 46);
        }
        return;
    }
    track_t *t = &player.tracks[player.current];
    ciel_canvas_fill(c, 8, bottom - size - 58, side - 16, 1, EDGE);
    cover(c, (side - size) / 2, bottom - size - 47, size);
    ciel_canvas_text(c, 11, bottom - 41, side - 20, *t->album ? t->album : t->title, INK);
    ciel_canvas_text(c, 11, bottom - 22, side - 20, t->artist, INK);
}

static void table(ciel_canvas_t *c, int w, int bottom)
{
    int side = side_width(w), right = w - 17;
    if (side && c->tx < side)
        sidebar(c, side, bottom);
    if (c->tx + c->width <= side)
        return;
    ciel_canvas_fill(c, side, BAR, w - side, bottom - BAR, WHITE);
    if (c->ty < LIST_Y) {
        ciel_canvas_gradient(c, side, BAR, w - side, 36, 0xeaf0f9, PALE);
        ciel_canvas_button(c, side + 10, BAR + 6, 62, 24, "+ Add", player.mode == PATH);
        ciel_canvas_button(c, side + 82, BAR + 6, 84, 24, "- Remove", false);
        int x = w - 168;
        if (x < side + 176)
            x = side + 176;
        bool edit = player.mode == FIND;
        ciel_canvas_fill(c, x, BAR + 6, w - x - 9, 24, WHITE);
        ciel_canvas_frame(c, x, BAR + 6, w - x - 9, 24, edit ? c->theme->accent : EDGE);
        int skip = (int)strlen(player.query) - (w - x - 28) / 8;
        const char *text = player.query + (skip > 0 && w - x >= 28 ? skip : 0);
        ciel_canvas_text(c, x + 6, BAR + 10, w - x - 20, edit || *text ? text : "Search", INK);
        if (edit)
            ciel_canvas_fill(c, x + 6 + strlen(text) * 8, BAR + 10, 1, 16, INK);
        const char *labels[] = {"Title", "Artist", player.category == GENRES ? "Genre" : "Album", "Time"};
        for (int i = TITLE; i <= TIME; i++) {
            int left = column(w, i), end = i == TIME ? right : column(w, i + 1);
            if (end <= left)
                continue;
            ciel_canvas_gradient(c, left, LIST_Y - 24, end - left, 24, 0xf4f8ff, 0xcad7ea);
            ciel_canvas_frame(c, left, LIST_Y - 24, end - left, 24, EDGE);
            ciel_canvas_text(c, left + (i ? 9 : 31), LIST_Y - 20, end - left - 10, labels[i], INK);
        }
    }
    ciel_rows_t view = {LIST_Y, ROW, player.scroll, visible_rows(bottom + FOOT), player.shown};
    ciel_range_t range = ciel_canvas_rows(c, view);
    for (int j = range.begin; j < range.end; j++) {
        int y = LIST_Y + (j - view.first) * ROW;
        int id = player.rows[j];
        track_t *t = &player.tracks[id];
        bool selected = id == player.selected;
        if (selected)
            ciel_canvas_gradient(c, side, y, right - side, ROW, 0x285cb4, 0x204a95);
        if (id == player.current || t->favorite || t->queued)
            ciel_canvas_icon(c, id == player.current ? (player.paused ? "pause" :
                             player.finished ? "stop" : "volume") : t->favorite ? "star" : "play",
                             side + 7, y + 2, 16);
        char time[16] = "--:--";
        if (t->seconds)
            time_text(time, t->seconds);
        const char *cells[] = {t->title, t->artist, player.category == GENRES ? t->genre : t->album, time};
        for (int i = TITLE; i <= TIME; i++) {
            int x = column(w, i) + (i ? 9 : 31), end = i == TIME ? right : column(w, i + 1);
            ciel_canvas_text(c, x, y + 3, end - x - 4, *cells[i] ? cells[i] : "-", selected ? WHITE : INK);
        }
    }
    if (!player.shown)
        ciel_canvas_text(c, side + 15, LIST_Y + 12, right - side - 20,
                         *player.query ? "No matching tracks" : "No tracks in this view", c->theme->muted);
    int top = LIST_Y - 24, rows = visible_rows(bottom + FOOT);
    ciel_canvas_fill(c, right, top, 17, bottom - top, 0xeff4fb);
    ciel_canvas_frame(c, right, top, 17, bottom - top, EDGE);
    ciel_canvas_button(c, right, top, 17, 17, "", false);
    ciel_canvas_button(c, right, bottom - 17, 17, 17, "", false);
    ciel_canvas_icon(c, "up", right, top, 16);
    ciel_canvas_icon(c, "down", right, bottom - 17, 16);
    if (player.shown > rows) {
        int length = bottom - top - 34;
        int thumb = length * rows / player.shown;
        if (thumb < 12)
            thumb = 12;
        int offset = (length - thumb) * player.scroll / (player.shown - rows);
        ciel_canvas_button(c, right, top + 17 + offset, 17, thumb, "", false);
    }
}

int control_x(int w, int action)
{
    if (action <= NEXT)
        return 8 + (action - PREVIOUS) * (w < 330 ? 32 : 37);
    if (action == SWITCH)
        return w - 51;
    if (action == MUTE)
        return w >= 360 ? w - 148 : -1;
    if (action == EQ)
        return !player.mini && w >= 500 ? w - 195 : -1;
    if (w < 390)
        return -1;
    return w - (player.mini || w < 500 ? 238 : 276) + (action - SHUFFLE) * 37;
}

enum { SEEK_KNOB = 18 };

static int seek_left(void)
{
    return player.mini ? 10 : 62;
}

void invalidate_position(ciel_widget_view_t *v, unsigned previous)
{
    int w = v->width, h = v->height, x = seek_left();
    ciel_box_t old = ciel_slider_thumb(x, h - 46, w - x * 2, previous,
                                      player.total_frames, SEEK_KNOB);
    ciel_box_t now = ciel_slider_thumb(x, h - 46, w - x * 2, player.played_frames,
                                      player.total_frames, SEEK_KNOB);
    if (old.x != now.x) {
        ciel_widget_invalidate(v, old.x, old.y, old.width, old.height);
        ciel_widget_invalidate(v, now.x, now.y, now.width, now.height);
    }
    if (player.rate && previous / player.rate != player.played_frames / player.rate) {
        if (!player.mini)
            ciel_widget_invalidate(v, 10, h - 54, 50, 16);
        else if (w >= 300)
            ciel_widget_invalidate(v, w - 115, (h - FOOT) / 2 - 8, 48, 16);
    }
}

static void controls(ciel_canvas_t *c, int w, int h)
{
    const track_t *t = player.current < 0 ? NULL : &player.tracks[player.current];
    const char *title = player.notice ? player.notice : player.error ? player.error :
                        t ? t->title : "No track";
    char elapsed[16], duration[16] = "--:--", info[128] = "";
    time_text(elapsed, player.rate ? player.played_frames / player.rate : 0);
    if (player.total_frames && player.rate)
        time_text(duration, (player.total_frames + player.rate / 2) / player.rate);
    if (t && *t->artist) {
        ciel_strlcpy(info, t->artist, sizeof(info));
        if (!player.mini || *t->album)
            ciel_strlcpy(info + strlen(info), " - ", 4);
    }
    int top = player.mini ? 0 : h - FOOT;
    ciel_canvas_gradient(c, 0, top, w, h - top, 0xe6edf8, 0xcddaea);
    ciel_canvas_fill(c, 0, h - FOOT, w, 1, EDGE);
    ciel_canvas_fill(c, 0, h - FOOT + 1, w, 1, WHITE);
    int bar = seek_left();
    if (player.mini) {
        int size = h - FOOT - 10;
        if (size > 54)
            size = 54;
        if (size > 0)
            cover(c, 7, (h - FOOT - size) / 2, size);
        int x = 18 + size, y = (h - FOOT) / 2;
        if (t)
            ciel_strlcpy(info + strlen(info), t->album, sizeof(info) - strlen(info));
        int room = w - x - (w >= 300 ? 126 : 8);
        ciel_canvas_text(c, x, y - 18, room, title, INK);
        ciel_canvas_text(c, x + 1, y - 18, room - 1, title, INK);
        ciel_canvas_text(c, x, y + 2, room, info, INK);
        if (w >= 300) {
            ciel_canvas_text(c, w - 115, y - 8, 48, elapsed, INK);
            ciel_canvas_text(c, w - 67, y - 8, 8, "/", INK);
            ciel_canvas_text(c, w - 51, y - 8, 48, duration, INK);
        }
    } else {
        ciel_canvas_text(c, 10, h - 54, 50, elapsed, INK);
        ciel_canvas_text(c, w - 52, h - 54, 50, duration, INK);
        if (player.error || player.notice)
            info[0] = 0;
        ciel_strlcpy(info + strlen(info), title, sizeof(info) - strlen(info));
        int available = control_x(w, SHUFFLE) - 171;
        ciel_canvas_text(c, 165, h - 26, available, (int)strlen(info) * 8 <= available ? info : title, INK);
    }
    ciel_canvas_slider(c, bar, h - 46, w - bar * 2, player.played_frames, player.total_frames, SEEK_KNOB);
    int y = h - 31;
    const char *icons[] = {NULL, "prev", !t || player.paused || player.finished || player.error ?
                           "play" : "pause", "stop", "next", NULL, "refresh", NULL,
                           player.volume.muted ? "volume_mute" : "volume", NULL};
    for (int a = PREVIOUS; a <= SWITCH; a++) {
        int x = control_x(w, a);
        if (x < 0)
            continue;
        if (a != MUTE)
            ciel_canvas_button(c, x, y, w < 330 ? 28 : 33, 23, a == EQ ? "EQ" : NULL,
                               (a == SHUFFLE && player.shuffle) || (a == REPEAT && player.repeat) ||
                               (a == EQ && player.bass));
        if (icons[a])
            ciel_canvas_icon(c, icons[a], x + (a == MUTE ? 0 : 8), y + 4, 16);
        if (a == MUTE)
            ciel_canvas_slider(c, w - 125, y + 11, 64, player.volume.volume, 100, 10);
        if (a == SWITCH) {
            ciel_canvas_frame(c, x + 8, y + 6, 16, 11, INK);
            ciel_canvas_fill(c, x + 9, y + (player.mini ? 7 : 13), 14, 3, INK);
        }
        if (a == SHUFFLE) {
            for (int j = 0; j < 14; j++) {
                ciel_canvas_fill(c, x + 9 + j, y + 7 + j * 8 / 13, 2, 2, INK);
                ciel_canvas_fill(c, x + 9 + j, y + 15 - j * 8 / 13, 2, 2, INK);
            }
            for (int j = 0; j < 4; j++) {
                ciel_canvas_fill(c, x + 23 - j, y + 7 - j, 1, 2 * j + 1, INK);
                ciel_canvas_fill(c, x + 23 - j, y + 16 - j, 1, 2 * j + 1, INK);
            }
        }
    }
}

void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context)
{
    (void)context;
    int w = v->width, h = v->height;
    if (!player.mini && c->ty < h - FOOT)
        table(c, w, h - FOOT);
    if (player.mini || c->ty + c->height > h - FOOT)
        controls(c, w, h);
    if (player.mode != PATH && player.mode != SHORTCUTS)
        return;
    int width = w > 440 ? 406 : w - 20, height = player.mode == PATH ? 100 : 178;
    int x = (w - width) / 2, y = (h - height) / 2;
    ciel_canvas_fill(c, x, y, width, height, PALE);
    ciel_canvas_frame(c, x, y, width, height, EDGE);
    if (player.mode == PATH) {
        ciel_canvas_text(c, x + 12, y + 10, width - 24, "Add an audio file or folder", INK);
        ciel_canvas_fill(c, x + 12, y + 34, width - 24, 24, WHITE);
        ciel_canvas_frame(c, x + 12, y + 34, width - 24, 24, EDGE);
        int skip = (int)strlen(player.path) - (width - 40) / 8;
        const char *s = player.path + (skip > 0 ? skip : 0);
        ciel_canvas_text(c, x + 18, y + 38, width - 36, s, INK);
        ciel_canvas_fill(c, x + 18 + strlen(s) * 8, y + 38, 1, 16, INK);
        ciel_canvas_text(c, x + 12, y + 69, width - 24, "Enter: Add    Esc: Cancel", INK);
    } else {
        const char *lines[] = {"Music Player", "Ctrl+M   Mini player / Library", "Space    Pause / Resume",
            "[ / ]    Previous / Next", "Arrows   Seek in WAV / select track",
            "Ctrl+F   Search     Ctrl+O   Add", "EQ       Bass boost    Esc   Close help"};
        for (int i = 0; i < 7; i++)
            ciel_canvas_text(c, x + 12, y + 12 + 22 * i, width - 24, lines[i], INK);
    }
}
