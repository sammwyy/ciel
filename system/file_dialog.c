#include <ciel/file_dialog.h>
#include <ciel/string.h>

static ciel_widget_view_t ui;
static ciel_file_dialog_t picker;

static void paint(ciel_widget_view_t *view, ciel_canvas_t *canvas, void *context)
{
    (void)view;
    (void)context;
    ciel_file_paint(&picker, canvas);
}

/* An entire multi-selection fits in one shared page. Never export picker
 * pointers, unrelated directory entries, or a writable descriptor. */
static int reply(void)
{
    int fd = ciel_shared_create(sizeof(ciel_file_selection_t));
    if (fd < 0)
        return 2;
    ciel_file_selection_t *data = ciel_shared_map(fd, CIEL_MAP_READ | CIEL_MAP_WRITE);
    if (!data)
        return 2;
    data->picked = picker.picked;
    data->folder_result = picker.folder_result;
    ciel_strlcpy(data->directory, picker.directory, sizeof(data->directory));
    for (unsigned i = 0; !picker.folder_result && i < picker.picked; i++)
        ciel_strlcpy(data->picks[i], picker.picks[i], CIEL_NAME_MAX);
    ciel_shared_unmap(data);
    ciel_message_t msg = {.descriptor = ciel_shared_readonly(fd)};
    ciel_close(fd);
    if (msg.descriptor < 0)
        return 2;
    int r = ciel_message_send(0, &msg);
    ciel_close(msg.descriptor);
    return r ? 2 : 0;
}

int main(int argc, char **argv)
{
    static const char *titles[] = {"Open file", "Open files", "Select folder", "Save as"};
    if (argc != 5 || strlen(argv[1]) != 1)
        return 2;
    unsigned mode = argv[1][0] - '0';
    const char *filter = *argv[3] ? argv[3] : NULL;
    if (mode > CIEL_FILE_SAVE ||
        (ciel_file_begin(&picker, mode, argv[2], filter, argv[4]) &&
         ciel_file_begin(&picker, mode, "/", filter, argv[4])))
        return 2;
    picker.standalone = true;
    if (ciel_widget_open(&ui, titles[mode], 484, 356) < 0)
        return 2;
    ui.on_paint = paint;
    ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
    int result = 2;
    while (!ciel_widget_flush(&ui)) {
        unsigned ready;
        ciel_gui_event_t event;
        int next = ciel_widget_next(&ui, 0, &ready, &event);
        if (next != 1 || ready || event.type == CIEL_GUI_CLOSE) {
            result = 1;
            break;
        }
        if (event.type == CIEL_GUI_RESIZE)
            ui.dirty = true;
        int choice = ciel_file_event(&picker, &ui, &event);
        if (choice != CIEL_DIALOG_WAIT) {
            result = choice == CIEL_DIALOG_ACCEPT ? reply() : 1;
            break;
        }
    }
    ciel_widget_close(&ui);
    return result;
}
