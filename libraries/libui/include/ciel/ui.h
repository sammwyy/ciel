#ifndef CIEL_LIBUI_UI_H
#define CIEL_LIBUI_UI_H

#include <ciel/api.h>

typedef struct {
    int handle;
    unsigned columns, rows;
    unsigned x, y;
    char cells[CIEL_GUI_TEXT_SIZE];
} ciel_ui_t;

int ciel_ui_open(ciel_ui_t *ui, const char *title,
                  unsigned width, unsigned height);
void ciel_ui_clear(ciel_ui_t *ui);
void ciel_ui_text(ciel_ui_t *ui, unsigned x, unsigned y, const char *text);
void ciel_ui_puts(ciel_ui_t *ui, const char *text);
int ciel_ui_present(ciel_ui_t *ui);

#endif
