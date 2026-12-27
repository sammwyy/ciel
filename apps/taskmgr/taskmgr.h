#ifndef TASK_MANAGER_H
#define TASK_MANAGER_H

#include <ciel/widgets.h>

enum { HISTORY = 60, MAX_ROWS = 16, MAX_DEVICES = 64 };
enum { PROCESSES, PERFORMANCE, MEMORY, DEVICES, GRAPHICS, TABS };
enum { NAME, PID, USER, CPU, RAM, THREADS, COLUMNS };
enum { NONE, PROPERTIES, CONFIRM, HELP };
enum { TABLE = 62, HEADER = 24, ROW = 23, FOOTER = 80, SCROLL = 18 };
enum { BUTTON = 106, BUTTON_GAP = 7 };

typedef struct {
    ciel_process_info_t info;
    ciel_task_info_t task;
    char name[CIEL_NAME_MAX], icon[CIEL_ICON_KEY_MAX];
    unsigned cpu_percent;
} row_t;

typedef struct {
    row_t rows[MAX_ROWS];
    ciel_pci_info_t devices[MAX_DEVICES];
    int count, device_count, selected;
    unsigned threads, bound, self;
    ciel_load_info_t load;
    ciel_frame_stats_t graphics;
    ciel_scanout_stats_t scanout;
    unsigned interval;
    uint8_t fps[HISTORY];
    uint8_t cpu[HISTORY], mem[HISTORY];
    int samples;
    int tab, sort, scroll, modal;
    bool descending, paused, private_only;
    const char *message;
} manager_t;

extern manager_t tm;
const int *tab_edges(int width);
void sample(void);
void sample_devices(void);
void sort_rows(void);
unsigned usage(const row_t *row);
int column_x(int width, int index);
int visible_rows(int height);
ciel_scrollbar_t table_scrollbar(int width, int height);
ciel_dialog_t manager_dialog(int width, int height);
void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context);

#endif
