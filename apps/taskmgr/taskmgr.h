#ifndef TASK_MANAGER_H
#define TASK_MANAGER_H

#include <ciel/widgets.h>

enum { HISTORY = 60, MAX_DEVICES = 64 };
enum { APPS, PROCESSES, PERFORMANCE, MEMORY, DEVICES, GRAPHICS, TABS };
enum { NAME, PID, USER, CPU, RAM, THREADS, COLUMNS };
enum { NONE, PROPERTIES };
enum { TABLE = 62, HEADER = 24, ROW = 23, FOOTER = 80, SCROLL = 18 };
enum { BUTTON = 106, BUTTON_GAP = 7 };

typedef struct {
    ciel_process_info_t info;
    ciel_task_info_t task;
    char name[CIEL_NAME_MAX], icon[CIEL_ICON_KEY_MAX];
    unsigned cpu_percent;
    unsigned group_cpu, group_ram, group_threads;
    uint16_t ancestor_mask;
    uint8_t depth, child_count;
    bool has_children, collapsed, is_last;
    bool is_system, is_app, is_header;
} row_t;

typedef struct {
    row_t *rows, *all_rows;
    ciel_pci_info_t devices[MAX_DEVICES];
    int count, total_count, app_count, user_count, system_count, device_count, selected;
    unsigned threads, bound, self;
    ciel_load_info_t load;
    ciel_memory_map_t memmap;
    bool has_memmap;
    int mem_selected;
    ciel_frame_stats_t graphics;
    ciel_scanout_stats_t scanout;
    unsigned interval;
    uint8_t fps[HISTORY];
    uint8_t cpu[HISTORY], mem[HISTORY];
    int samples;
    int tab, sort, scroll, modal;
    bool descending, paused, private_only, tree_view;
    const char *message;
} manager_t;

extern manager_t tm;
const int *tab_edges(int width);
void sample(void);
void sample_devices(void);
void sort_rows(void);
void toggle_collapse(uint32_t pid);
const row_t *find_process(uint32_t pid);
int terminate_tree(uint32_t pid);
unsigned usage(const row_t *row);
int column_x(int width, int index);
int visible_rows(int height);
ciel_scrollbar_t table_scrollbar(int width, int height);
ciel_dialog_t manager_dialog(int width, int height);
void paint(ciel_widget_view_t *v, ciel_canvas_t *c, void *context);
void memory_paint(ciel_canvas_t *c, int w, int h);
void memory_click(int x, int y, int w, int h);

#endif
