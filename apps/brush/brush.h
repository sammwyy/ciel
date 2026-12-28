#pragma once
#include "paint.h"
#include <ciel/file_dialog.h>

enum {
    NEW = 1,
    OPEN,
    SAVE,
    SAVE_AS,
    QUIT,
    UNDO,
    REDO,
    CUT,
    COPY,
    PASTE,
    INSERT,
    ALL,
    DELETE_AREA,
    CROP,
    RESIZE,
    CLEAR,
    FILLED,
    ZOOM_IN,
    ZOOM_OUT,
    NORMAL,
    FIT,
    GRID,
    COLOR,
    TRANSPARENT,
    SWAP,
    HELP,
    SMALLER,
    BIGGER,
    TIP,
    PALETTE,
    TOOL = 100
};
enum modal { NONE, PICKING, DISCARD, OVERWRITE, DIMENSIONS, MIXER, LABEL, GUIDE, FLATTEN };
enum { TOP = 58, LEFT = 72, FOOT = 78, CUSTOM = 12, SCALE = 256 };
typedef struct {
    ciel_widget_view_t ui;
    document_t doc;
    image_t floating;
    rect_t selection, cutout;
    pen_t pen;
    uint32_t fg, bg;
    int zoom, pan_x, pan_y, hover_x, hover_y, hot;
    bool grid, fit, transparent;
    enum modal modal;
    int command, field;
    char path[CIEL_PATH_MAX], target[CIEL_PATH_MAX], input[2][96];
    ciel_input_edit_t edit[2];
    const char *message;
} editor_t;

extern editor_t app;
extern const char *const tool_names[TOOLS];
rect_t paper(void);
void load_tools(void);
void prepare_view(ciel_widget_view_t *v, void *ctx);
ciel_box_t field_box(int index);
void paint_window(ciel_widget_view_t *view, ciel_canvas_t *c, void *ctx);
int button_at(int x, int y);
void command(unsigned id);
ciel_dialog_t dialog(void);
void load_palette(void);
void next_palette(void);
void paint_palette(ciel_canvas_t *c);
bool palette_click(int x, int y, bool right);
void start_mixer(void);
void accept_mixer(void);
void paint_mixer(ciel_canvas_t *c, rect_t box);
bool mixer_event(const ciel_gui_event_t *e, rect_t box);
uint32_t checker(int x, int y, int step);
