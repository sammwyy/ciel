#ifndef CIEL_FILE_DIALOG_H
#define CIEL_FILE_DIALOG_H

#include <ciel/widgets.h>

enum { CIEL_FILE_OPEN, CIEL_FILE_MULTI, CIEL_FILE_FOLDER, CIEL_FILE_SAVE };
enum { CIEL_FILE_PAGE = 16, CIEL_FILE_PICKS = 32 };

/* In-window modal. No borrowed directory entries or open descriptors.
 * Filter is a borrowed comma-separated list of extensions, or NULL.
 * SAVE returns a target only: the caller owns write and conflict policy. */
typedef struct {
    unsigned mode, page, count, row, first, picked, focus;
    bool more, folder_result;
    const char *filter, *error;
    char directory[CIEL_PATH_MAX], location[CIEL_PATH_MAX], name[CIEL_NAME_MAX];
    char picks[CIEL_FILE_PICKS][CIEL_NAME_MAX];
    ciel_dirent_t entries[CIEL_FILE_PAGE];
    ciel_input_edit_t path_edit, name_edit;
    uint32_t clicked, click_time;
} ciel_file_dialog_t;

int ciel_file_begin(ciel_file_dialog_t *d, unsigned mode, const char *directory,
                    const char *filter, const char *name);
/* Start beside an absolute document, or in a known personal folder if
 * the document is NULL or its parent is no longer available. */
int ciel_file_beside(ciel_file_dialog_t *d, unsigned mode, const char *document,
                     unsigned fallback, const char *filter);
void ciel_file_paint(ciel_file_dialog_t *d, ciel_canvas_t *c);
int ciel_file_event(ciel_file_dialog_t *d, ciel_widget_view_t *v, const ciel_gui_event_t *ev);
int ciel_file_result(const ciel_file_dialog_t *d, unsigned index, char *path, unsigned capacity);

#endif
