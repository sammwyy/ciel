#pragma once
#include "fetch.h"
#include <ciel/reader.h>
#include <ciel/string.h>
#include <ciel/widgets.h>
#include <css.h>
#include <html.h>

enum { MAX_IMAGES = 32, MAX_SHEETS = 6, TRACK = 16, STRIP = 29, BAR = STRIP + 38, STATUS = 24 };

typedef struct {
    char *data;
    int fd;
    unsigned size;
    char url[URL_SIZE];
    char name[CIEL_NAME_MAX];
    char partial_path[CIEL_PATH_MAX];
    bool plain, latin, bundled;
} resource_t;

bool resolve(const char *base, const char *ref, char out[URL_SIZE]);
bool subresource(const char *base, const char *ref, char out[URL_SIZE]);
typedef struct {
    int pid, stage;
    fetch_t *job;
    char error[112];
} transfer_t;
bool load_start(transfer_t *transfer, const char *url, const char *post, unsigned limit, unsigned mode);
int load_poll(transfer_t *transfer, resource_t *out);
void load_cancel(transfer_t *transfer);
void release(resource_t *r);
void suggest_name(const char *url, const char *provided, char name[CIEL_NAME_MAX]);
const char *save_resource(resource_t *r, const char *path);

typedef struct {
    uint32_t *pixels;
    uint8_t *indices;
    unsigned width, height;
} picture_t;
void picture_load(picture_t *image, const resource_t *source, unsigned *budget);

typedef struct control control_t;
typedef struct media {
    const char *tag;
    char *url;
    bool video;
    unsigned poster;
    struct media *next;
} media_t;
typedef struct {
    int x, y, w, h;
    uint32_t color;
    uint32_t gradient_end;
    const char *text, *link, *icon;
    const picture_t *image;
    control_t *control;
    media_t *media;
    uint8_t size, pattern, external;
    int8_t fraction;
    bool tiled, dotted, gradient;
    bool bold, italic, underline, mono, banner;
} box_t;

static inline void reader_draw(ciel_canvas_t *c, const box_t *b, int y, uint32_t color)
{
    reader_run_t run = {b->text, strlen(b->text), b->x, b->w, b->size, b->fraction,
                        b->bold, b->italic, b->mono, 0};
    reader_paint(c, &run, y, color);
}

typedef struct {
    resource_t source;
    control_t *controls, *active;
    media_t *media, *focused_media;
    char title[96];
    css_rule_t rules[384];
    css_sheet_t sheet;
    struct { char *url; resource_t data; } sheets[MAX_SHEETS];
    char *image_urls[MAX_IMAGES];
    char *external[MAX_IMAGES];
    uint8_t image_queue[MAX_IMAGES];
    uint8_t inline_images[MAX_IMAGES];
    unsigned inline_count, image_budget;
    unsigned styles, loaded, pictures;
    picture_t images[MAX_IMAGES];
    unsigned image_count;
    uint32_t background, gradient_end;
    int width, height, viewport, first_y, last_y, extent, pan;
    bool limited, partial, scripts, content, gradient, ordered;
    unsigned count, used, targets;
    struct { const char *id; int y; } anchors[96];
    box_t boxes[2048];
    char text[96 * 1024];
} page_t;

void player_close(media_t *media);
bool player_active(void);
bool player_loading(const media_t *media);
bool player_complete(int pid);
media_t *player_tick(void);
void player_event(media_t *media, int x, int width);
void player_draw(ciel_canvas_t *c, const box_t *box, int y, bool focused);

void forms_collect(page_t *p);
void forms_close(page_t *p);
control_t *form_find(page_t *p, const html_token_t *t, int *width, int *height);
bool form_editable(control_t *field);
bool form_enabled(control_t *field);
void form_draw(ciel_canvas_t *c, control_t *field, ciel_box_t bounds, bool active);
bool form_event(page_t *p, control_t *field, ciel_box_t bounds, const ciel_gui_event_t *e);
void form_submit(const char *url, const char *post, const char *problem);

page_t *page_open(resource_t *source, const char **error);
bool page_next_asset(page_t *p, transfer_t *transfer);
bool page_load_image(page_t *p, transfer_t *transfer, const char *url);
void page_asset(page_t *p, resource_t *r);
void page_close(page_t *p);
void page_layout(page_t *p, int width, int scroll, int visible);
void page_draw(const page_t *p, ciel_canvas_t *c, int scroll, const char *focus);
