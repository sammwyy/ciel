#ifndef CIEL_EXPLORER_H
#define CIEL_EXPLORER_H

#include <ciel/widgets.h>

enum {
    PATH_CAP = CIEL_PATH_MAX, MAX_ENTRIES = 64,
    BAR = CIEL_MENU_HEIGHT, TOOLBAR = 38, HEADER = 23,
    LIST_Y = BAR + TOOLBAR + HEADER, STATUS_H = 24, ROW_H = 22, TRACK = 17,
    MAX_PLACES = 20, ADDRESS_X = 151, TOOLS_W = 158, BUTTON = 33
};
enum { COL_NAME, COL_SIZE, COL_TYPE, COL_DATE, COL_END };

typedef struct {
    ciel_dirent_t file;
    uint32_t date;
    bool link, broken;
    const char *icon, *type;
    char app_name[CIEL_NAME_MAX], app_icon[CIEL_ICON_KEY_MAX];
} entry_t;

typedef struct {
    const char *path, *filter;
    const entry_t *entries;
    unsigned count, selected, scroll, page;
    bool more, tree, simple, editing, descending;
    int sort;
    ciel_tree_item_t places[MAX_PLACES];
    int place_count, place_scroll;
    uint64_t marked;
    ciel_input_edit_t edit;
    ciel_split_t split;
    const uint32_t *pixels;
    unsigned image_w, image_h;
    char audio[28];
} browser_t;

bool has_suffix(const char *name, const char *suffix);
static inline const char *display_name(const entry_t *e)
{
    return e->app_name[0] ? e->app_name : e->file.name;
}

static inline const char *display_icon(const entry_t *e)
{
    return e->app_icon[0] ? e->app_icon : e->icon;
}
void describe_entry(entry_t *entry);
void file_size(char out[24], uint64_t bytes);
void thumbnail(browser_t *b, const char *path, unsigned cache_bytes);
void audio_summary(browser_t *b, const char *path);
ciel_split_layout_t browser_split(int width, int height);
int sidebar_width(const browser_t *b, int width);
ciel_scrollbar_t list_scrollbar(const browser_t *b, int w, int h);
int column_x(const browser_t *b, int width, int column);
ciel_tree_t sidebar_tree(const browser_t *b, int width, int height);
int sidebar_limit(const browser_t *b, int width, int height);
int address_end(int width);
ciel_box_t address_box(int width);
bool breadcrumb_hit(const char *path, int width, int click_x, char out[PATH_CAP]);
void paint_browser(ciel_canvas_t *c, browser_t *b);

#endif
