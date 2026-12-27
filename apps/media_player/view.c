#include "player.h"
#include <ciel/string.h>

ciel_split_layout_t player_split(int w, int h)
{
    return (ciel_split_layout_t){{0, BAR, w, h - BAR - FOOT}, w < 660 ? 142 : 180, 142, 313, false};
}

int side_width(int w)
{
    return ciel_split_extent(&player.split, player_split(w, 0));
}

int visible_rows(int h)
{
    return h > LIST_Y + FOOT + ROW ? (h - LIST_Y - FOOT) / ROW : 1;
}

ciel_grid_t track_grid(int w, int h, int edges[TIME + 2])
{
    int x = side_width(w), end = w - 17, room = end - x - 64;
    edges[TITLE] = x;
    edges[ARTIST] = room >= 220 ? x + room * (room >= 410 ? 41 : room >= 320 ? 38 : 60) / 100 : end-64;
    edges[ALBUM] = room >= 320 ? x + room * (room >= 410 ? 69 : 62) / 100 : end-64;
    edges[TIME] = end - 64;
    edges[TIME+1] = end;
    ciel_rows_t rows = {LIST_Y, ROW, player.scroll, visible_rows(h), player.shown};
    int selected = -1;
    for (int i = rows.first; i < rows.count && i < rows.first + rows.visible; i++)
        if (player.rows[i] == player.selected) {
            selected = i;
            break;
        }
    return (ciel_grid_t){rows, edges, TIME+1, selected};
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
    ciel_canvas_frame(c, x - 1, y - 1, size + 2, size + 2, c->theme->surface);
    if (player.current >= 0 && player.cover)
        ciel_canvas_image(c, x, y, size, size, player.cover, player.image_w, player.image_h);
    else {
        ciel_canvas_gradient(c, x, y, size, size, c->theme->accent, c->theme->panel);
        ciel_canvas_icon(c, "music", x + size / 2 - 24, y + size / 2 - 24, 48);
    }
}

static void sidebar(ciel_canvas_t *c, int side, int bottom)
{
    static const char *const names[] = {"All tracks", "Artists", "Albums", "Genres", "Play queue", "Favorites"};
    static const char *const icons[] = {"music", "user", "audio_file", "menu_folder", "play", "star"};
    bool folders = player.category == FOLDERS;
    int top = BAR + 30;
    ciel_canvas_gradient(c, 0, top, side - 1, bottom - top, c->theme->background, c->theme->panel);
    ciel_canvas_sidebar_tabs(c, (ciel_box_t){0, BAR, side, top - BAR}, "Library", "Folders", folders);
    ciel_canvas_split(c, &player.split, player_split(c->surface_width, bottom + FOOT));
    int y = BAR + 38, count = folders ? player.folder_count : FOLDERS;
    for (int i = 0; i < count; i++) {
        y = sidebar_y(i);
        if (y + 24 > bottom)
            return;
        if (i == FAVORITES && !folders)
            ciel_canvas_fill(c, 9, y - 8, side - 18, 1, c->theme->border);
        if (i == (folders ? player.folder : player.category)) {
            ciel_canvas_gradient(c, 6, y, side - 12, 23, c->theme->panel_light,
                                 ciel_color_midpoint(c->theme->panel, c->theme->border));
            ciel_canvas_frame(c, 6, y, side - 12, 23, c->theme->border);
        }
        const char *name = folders ? filename(player.folders[i]) : names[i];
        ciel_canvas_icon(c, folders ? "folder" : icons[i], 12, y + 4, 16);
        ciel_canvas_text(c, 34, y + 4, side - 40, *name ? name : "/", c->theme->foreground);
    }
    if (player.current < 0)
        return;
    int size = bottom - y - 82;
    if (size > side - 24)
        size = side - 24;
    if (size < 48) {
        if (bottom - y >= 82) {
            ciel_canvas_fill(c, 8, bottom - 56, side - 16, 1, c->theme->border);
            cover(c, (side - 46) / 2, bottom - 51, 46);
        }
        return;
    }
    const ciel_track_record_t *t = &player.playing;
    ciel_canvas_fill(c, 8, bottom - size - 58, side - 16, 1, c->theme->border);
    cover(c, (side - size) / 2, bottom - size - 47, size);
    ciel_canvas_text(c, 11, bottom - 41, side - 20, *t->tags.album ? t->tags.album : t->tags.title, c->theme->foreground);
    ciel_canvas_text(c, 11, bottom - 22, side - 20, t->tags.artist, c->theme->foreground);
}

ciel_box_t search_box(int w)
{
    int min = side_width(w) + 176;
    int x = w - 168 < min ? min : w - 168;
    return (ciel_box_t){x, BAR + 6, w - x - 9, 24};
}

ciel_scrollbar_t track_scrollbar(int w, int h)
{
    int top = LIST_Y - 24;
    return (ciel_scrollbar_t){w - 17, top, 17, h - FOOT - top,
                              player.scroll, visible_rows(h), player.shown};
}

static void track_cell(ciel_canvas_t *c, ciel_cell_t cell, const void *context)
{
    (void)context;
    int id = player.rows[cell.row];
    const track_t *ref = &player.tracks[id];
    const ciel_track_record_t *t = id == player.current ? &player.playing : track_record(id);
    const char *text;
    char time[16] = "--:--";
    switch (cell.column) {
    case TITLE:
        if (id == player.current || ref->favorite || ref->queued)
            ciel_canvas_icon(c, id == player.current ? (player.paused ? "pause" :
                             player.finished ? "stop" : "volume") : ref->favorite ? "star" : "play",
                             cell.x + 7, cell.y + 2, 16);
        text = t->tags.title;
        break;
    case ARTIST: text = t->tags.artist; break;
    case ALBUM: text = player.category == GENRES ? t->tags.genre : t->tags.album; break;
    default:
        if (t->tags.seconds)
            time_text(time, t->tags.seconds);
        text = time;
        break;
    }
    int pad = cell.column == TITLE ? 31 : 9;
    ciel_canvas_text(c, cell.x + pad, cell.y + 3, cell.width - pad - 4, *text ? text : "-",
                     cell.selected ? c->theme->accent_text : c->theme->foreground);
}

static void table(ciel_canvas_t *c, int w, int bottom)
{
    int side = side_width(w), right = w - 17, top = LIST_Y - 24;
    if (side && c->tx < side)
        sidebar(c, side, bottom);
    if (c->tx + c->width <= side)
        return;
    int edges[TIME+2];
    ciel_grid_t grid = track_grid(w, bottom + FOOT, edges);
    ciel_canvas_fill(c, side, LIST_Y, right - side, bottom - LIST_Y, c->theme->surface);
    if (c->ty < LIST_Y) {
        ciel_canvas_gradient(c, side, BAR, w - side, top - BAR, c->theme->background, c->theme->panel);
        ciel_canvas_fill(c, side, top - 1, w - side, 1, c->theme->border);
        ciel_canvas_button(c, side + 10, BAR + 6, 62, 24, "+ Add", player.picker.pid != 0);
        ciel_canvas_button(c, side + 82, BAR + 6, 84, 24, "- Remove", false);
        ciel_box_t box = search_box(w);
        bool edit = player.mode == FIND;
        ciel_canvas_input(c, box, player.query, &player.search, edit);
        if (!edit && !*player.query)
            ciel_canvas_text(c, box.x + 6, BAR + 10, box.width - 12, "Search", c->theme->muted);
        const char *labels[] = {"Title", "Artist", player.category == GENRES ? "Genre" : "Album", "Time"};
        ciel_canvas_gradient(c, side, top, right - side, 24, c->theme->panel_light, c->theme->panel);
        ciel_canvas_fill(c, side, LIST_Y - 1, right - side, 1, c->theme->border);
        for (int i = TITLE; i <= TIME; i++) {
            int left = edges[i], end = edges[i+1];
            if (end <= left)
                continue;
            if (left > side)
                ciel_canvas_fill(c, left, top, 1, 24, c->theme->border);
            ciel_canvas_text(c, left + (i ? 9 : 31), LIST_Y - 20, end - left - 10, labels[i], c->theme->foreground);
        }
    }
    ciel_canvas_grid(c, grid, track_cell, NULL);
    if (!player.shown)
        ciel_canvas_text(c, side + 15, LIST_Y + 12, right - side - 20,
                         *player.query ? "No matching tracks" : "No tracks in this view", c->theme->muted);
    ciel_canvas_scrollbar(c, track_scrollbar(w, bottom + FOOT));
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

int seek_left(void)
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
        if (!player.mini) {
            ciel_widget_invalidate(v, 10, h - 54, 50, 16);
            ciel_widget_invalidate(v, w - 58, h - 54, 56, 16);
        } else if (w >= 300)
            ciel_widget_invalidate(v, w - 115, (h - FOOT) / 2 - 18, 112, 36);
    }
}

static void controls(ciel_canvas_t *c, int w, int h)
{
    const ciel_track_record_t *t = player.current < 0 ? NULL : &player.playing;
    const char *title = player.notice ? player.notice : player.error ? player.error :
                        t ? t->tags.title : "No track";
    char elapsed[16], duration[16] = "--:--", info[128] = "";
    time_text(elapsed, player.rate ? player.played_frames / player.rate : 0);
    char remaining[17] = "-";
    bool known = player.total_frames && player.rate;
    if (known) {
        unsigned seconds = player.total_frames / player.rate +
                           (player.total_frames % player.rate >= player.rate / 2);
        unsigned played = player.played_frames / player.rate;
        time_text(duration, seconds);
        time_text(remaining + 1, seconds > played ? seconds - played : 0);
    }
    if (t && *t->tags.artist) {
        ciel_strlcpy(info, t->tags.artist, sizeof(info));
        if (!player.mini || *t->tags.album)
            ciel_strlcpy(info + strlen(info), " - ", 4);
    }
    int top = player.mini ? 0 : h - FOOT;
    ciel_canvas_gradient(c, 0, top, w, h - top, c->theme->background, c->theme->panel);
    ciel_canvas_fill(c, 0, h - FOOT, w, 1, c->theme->border);
    ciel_canvas_fill(c, 0, h - FOOT + 1, w, 1, c->theme->surface);
    int bar = seek_left();
    if (player.mini) {
        int size = h - FOOT - 10;
        if (size > 54)
            size = 54;
        if (size > 0)
            cover(c, 7, (h - FOOT - size) / 2, size);
        int x = 18 + size, y = (h - FOOT) / 2;
        if (t)
            ciel_strlcpy(info + strlen(info), t->tags.album, sizeof(info) - strlen(info));
        int room = w - x - (w >= 300 ? 126 : 8);
        ciel_canvas_text(c, x, y - 18, room, title, c->theme->foreground);
        ciel_canvas_text(c, x + 1, y - 18, room - 1, title, c->theme->foreground);
        ciel_canvas_text(c, x, y + 2, room, info, c->theme->foreground);
        if (w >= 300) {
            int ty = known && y >= 18 ? y - 18 : y - 8;
            ciel_canvas_text(c, w - 115, ty, 48, elapsed, c->theme->foreground);
            ciel_canvas_text(c, w - 67, ty, 8, "/", c->theme->foreground);
            ciel_canvas_text(c, w - 51, ty, 48, duration, c->theme->foreground);
            if (known && y >= 18)
                ciel_canvas_text(c, w - 59, y + 2, 56, remaining, c->theme->foreground);
        }
    } else {
        ciel_canvas_text(c, 10, h - 54, 50, elapsed, c->theme->foreground);
        ciel_canvas_text(c, w - 58, h - 54, 56, known ? remaining : duration, c->theme->foreground);
        if (player.error || player.notice)
            info[0] = 0;
        ciel_strlcpy(info + strlen(info), title, sizeof(info) - strlen(info));
        int available = control_x(w, SHUFFLE) - 171;
        ciel_canvas_text(c, 165, h - 26, available, (int)strlen(info) * 8 <= available ? info : title, c->theme->foreground);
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
                               (a == EQ && (player.bands[0] || player.bands[1] || player.bands[2])));
        if (icons[a])
            ciel_canvas_icon(c, icons[a], x + (a == MUTE ? 0 : 8), y + 4, 16);
        if (a == MUTE)
            ciel_canvas_slider(c, w - 125, y + 11, 64, player.volume.volume, 100, 10);
        if (a == SWITCH) {
            ciel_canvas_frame(c, x + 8, y + 6, 16, 11, c->theme->foreground);
            ciel_canvas_fill(c, x + 9, y + (player.mini ? 7 : 13), 14, 3, c->theme->foreground);
        }
        if (a == SHUFFLE) {
            for (int j = 0; j < 14; j++) {
                ciel_canvas_fill(c, x + 9 + j, y + 7 + j * 8 / 13, 2, 2, c->theme->foreground);
                ciel_canvas_fill(c, x + 9 + j, y + 15 - j * 8 / 13, 2, 2, c->theme->foreground);
            }
            for (int j = 0; j < 4; j++) {
                ciel_canvas_fill(c, x + 23 - j, y + 7 - j, 1, 2 * j + 1, c->theme->foreground);
                ciel_canvas_fill(c, x + 23 - j, y + 16 - j, 1, 2 * j + 1, c->theme->foreground);
            }
        }
    }
}

static void details(ciel_canvas_t *c, int w, int h)
{
    const ciel_track_record_t *t = &player.playing;
    const ciel_audio_tags_t *tags = &t->tags;
    int width = w > 538 ? 514 : w - 16, height = 204;
    int x = (w-width)/2, y = BAR + (h-BAR-height)/2;
    int size = width > 450 ? 146 : 96;
    int col = x + size + 28;
    ciel_canvas_fill(c, x+3, y+3, width, height, c->theme->border);
    ciel_canvas_fill(c, x, y, width, height, c->theme->surface);
    ciel_canvas_frame(c, x, y, width, height, c->theme->border);
    ciel_canvas_gradient(c, x+1, y+1, width-2, 29, c->theme->accent, c->theme->selection);
    ciel_canvas_text(c, x+12, y+8, width-72, t->name, c->theme->accent_text);
    ciel_canvas_text(c, x+width-45, y+8, 32, "Esc", c->theme->accent_text);
    cover(c, x+14, y+32+(height-32-size)/2, size);
    char rate[16] = "", duration[16] = "";
    if (player.rate) {
        ciel_u32(rate, player.rate);
        ciel_strlcpy(rate+strlen(rate), " Hz", 4);
    }
    if (tags->seconds)
        time_text(duration, tags->seconds);
    const char *labels[] = {"Title", "Artist", "Album", "Genre", "Date", "Track", "Length", "Rate"};
    const char *values[] = {tags->title, tags->artist, tags->album, tags->genre, tags->date,
                            tags->track, duration, rate};
    for (int i = 0; i < 8; i++) {
        int row = y + 39 + i*20;
        ciel_canvas_text(c, col, row, 60, labels[i], c->theme->muted);
        ciel_canvas_text(c, col+64, row, x+width-col-72, *values[i] ? values[i] : "-", c->theme->foreground);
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
    if (player.mode == DETAILS && player.current >= 0)
        details(c, w, h);
    if (player.mode != SHORTCUTS)
        return;
    int width = w > 440 ? 406 : w - 20, height = 178;
    int x = (w - width) / 2, y = (h - height) / 2;
    ciel_canvas_fill(c, x, y, width, height, c->theme->panel);
    ciel_canvas_frame(c, x, y, width, height, c->theme->border);
    const char *lines[] = {"Music Player", "Ctrl+M   Mini player / Library", "Space    Pause / Resume",
        "[ / ]    Previous / Next", "Arrows   Seek 5 sec / select track",
        "Ctrl+F   Search     Ctrl+O   Add", "Tools    EQ / ReplayGain    Esc   Close help"};
    for (int i = 0; i < 7; i++)
        ciel_canvas_text(c, x + 12, y + 12 + 22 * i, width - 24, lines[i], c->theme->foreground);
}
