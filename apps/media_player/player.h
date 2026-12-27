#ifndef CIEL_AUDIO_PLAYER_H
#define CIEL_AUDIO_PLAYER_H

#include <ciel/file_dialog.h>
#include <ciel/media.h>

enum { MAX_TRACKS = 4096, MAX_FOLDERS = 12, BAR = CIEL_MENU_HEIGHT,
       LIST_Y = BAR + 60, ROW = 21, FOOT = 60, MINI_W = 412, MINI_H = 142, SEEK_KNOB = 18 };
enum { ALL, ARTISTS, ALBUMS, GENRES, QUEUE, FAVORITES, FOLDERS };
enum { TITLE, ARTIST, ALBUM, TIME, GENRE };
enum { PREVIOUS = 1, PLAY, STOP, NEXT, SHUFFLE, REPEAT, EQ, MUTE, SWITCH,
       ADD, REMOVE, SEARCH, FAVORITE, ENQUEUE, LIBRARY, DIRECTORY, HELP, QUIT, RESTART, INFO,
       BASS, MID, TREBLE, REPLAYGAIN, SAVE_LIBRARY };
enum { BROWSE, FIND, SHORTCUTS, DETAILS };

typedef struct {
    uint16_t record, hash, queued;
    uint8_t folder;
    bool favorite;
} track_t;

typedef struct {
    track_t *tracks;
    char folders[MAX_FOLDERS][CIEL_PATH_MAX];
    int count, folder_count, current, selected, scroll;
    uint16_t *rows;
    ciel_track_record_t playing;
    int shown, category, folder, sort;
    bool descending, mini, shuffle, repeat, paused, finished;
    unsigned replaygain;
    int bands[3], gain_db;
    ciel_replaygain_t levels;
    int mode;
    char query[CIEL_NAME_MAX];
    ciel_input_edit_t search;
    ciel_split_t split;
    ciel_file_portal_t picker;
    unsigned rate, played_frames, total_frames;
    ciel_audio_settings_t volume;
    const char *error, *notice;
    uint32_t *cover;
    unsigned image_w, image_h;
} player_t;

extern player_t player;
const char *filename(const char *path);
int add_path(const char *path, bool direct);
void scan_folder(int folder);
bool scan_pending(void);
bool scan_next(void);
void restore_favorites(void);
const ciel_track_record_t *track_record(int index);
void extend_rows(int from);
void open_library(bool restore);
bool save_library(void);
void close_library(void);
bool toggle_favorite(track_t *track);
int add_selection(const char *path, bool direct, unsigned *queue);
void load_cover(int folder, int fd);
int resume_track(bool restore);
void remember_track(void);
void rebuild(void);
void remove_track(void);
void close_track(void);
void start_track(int index);
void seek_to(unsigned frame);
void send_samples(void);
void toggle_pause(void);
void skip_track(int direction, bool automatic);
int side_width(int w);
ciel_split_layout_t player_split(int w, int h);
ciel_grid_t track_grid(int w, int h, int edges[TIME + 2]);
ciel_box_t search_box(int w);
ciel_scrollbar_t track_scrollbar(int w, int h);
int control_x(int w, int action);
int seek_left(void);
int sidebar_y(int index);
int visible_rows(int h);
void invalidate_position(ciel_widget_view_t *view, unsigned previous);
void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context);

#endif
