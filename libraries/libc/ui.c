#include <ciel/string.h>
#include <ciel/ui.h>

int ciel_ui_open(ciel_ui_t *ui, const char *title,
                  unsigned width, unsigned height)
{
    if (!ui || width < 180 || height < 120)
        return -1;
    ui->handle = ciel_gui_open(title, width, height);
    if (ui->handle < 0)
        return -1;
    ui->columns = (width - 4) / 8;
    ui->rows = (height - 22) / 16;
    if (ui->columns > CIEL_GUI_COLS)
        ui->columns = CIEL_GUI_COLS;
    if (ui->rows > CIEL_GUI_ROWS)
        ui->rows = CIEL_GUI_ROWS;
    ciel_ui_clear(ui);
    return 0;
}

void ciel_ui_clear(ciel_ui_t *ui)
{
    memset(ui->cells, ' ', ui->columns * ui->rows);
    ui->x = ui->y = 0;
}

void ciel_ui_text(ciel_ui_t *ui, unsigned x, unsigned y, const char *text)
{
    if (y >= ui->rows || x >= ui->columns)
        return;
    while (*text && x < ui->columns)
        ui->cells[y * ui->columns + x++] = *text++;
}

void ciel_ui_puts(ciel_ui_t *ui, const char *text)
{
    for (; *text; text++) {
        if (*text == '\n' || ui->x == ui->columns) {
            ui->x = 0;
            ui->y++;
            if (ui->y == ui->rows) {
                memmove(ui->cells, ui->cells + ui->columns,
                        (ui->rows - 1) * ui->columns);
                memset(ui->cells + (ui->rows - 1) * ui->columns,
                       ' ', ui->columns);
                ui->y--;
            }
        }
        if (*text != '\n')
            ui->cells[ui->y * ui->columns + ui->x++] = *text;
    }
}

int ciel_ui_present(ciel_ui_t *ui)
{
    return ciel_gui_present(ui->handle, ui->cells, ui->columns, ui->rows);
}
