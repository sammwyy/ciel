#include "taskmgr.h"
#include <ciel/msgbox.h>
#include <ciel/string.h>

static ciel_widget_view_t ui;
static bool closing;

enum { CLOSE, REFRESH, PAUSE, PRIVATE, TREE, SHOW_PROPERTIES, END, END_TREE, SHOW_HELP, FIRST_TAB };
static const ciel_menu_item_t file_items[] = {{.label = "Close", .action = CLOSE}};
static ciel_menu_item_t view_items[] = {
    {.label = "Applications", .action = FIRST_TAB + APPS},
    {.label = "Processes", .action = FIRST_TAB + PROCESSES},
    {.label = "Performance", .action = FIRST_TAB + PERFORMANCE},
    {.label = "Memory", .action = FIRST_TAB + MEMORY},
    {.label = "I/O", .action = FIRST_TAB + IO},
    {.label = "Graphics", .action = FIRST_TAB + GRAPHICS},
    {.label = "Devices", .action = FIRST_TAB + DEVICES},
    {.label = "Refresh    F5", .action = REFRESH}
};
static ciel_menu_item_t process_items[] = {
    {.label = "Properties", .action = SHOW_PROPERTIES},
    {.label = "End Process", .action = END},
    {.label = "End Process Tree", .action = END_TREE}
};
static ciel_menu_item_t options[] = {
    {.label = "Pause updates", .action = PAUSE},
    {.label = "Private memory only", .action = PRIVATE},
    {.label = "Process tree", .action = TREE}
};
static const ciel_menu_item_t help_items[] = {{.label = "Task Manager help", .action = SHOW_HELP}};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", file_items), CIEL_MENU("View", view_items),
    CIEL_MENU("Process", process_items), CIEL_MENU("Options", options),
    CIEL_MENU("Help", help_items)
};

static void scroll_to(int offset)
{
    int count = tm.tab == DEVICES ? tm.device_count : tm.count;
    int max = count - visible_rows(ui.height);
    if (offset > max)
        offset = max;
    tm.scroll = offset < 0 ? 0 : offset;
}

static void reveal(void)
{
    int n = visible_rows(ui.height);
    if (tm.selected < tm.scroll)
        scroll_to(tm.selected);
    else if (tm.selected >= tm.scroll + n)
        scroll_to(tm.selected - n + 1);
}

static void action(ciel_widget_view_t *v, unsigned id, void *context)
{
    (void)context;
    tm.message = NULL;
    switch (id) {
    case CLOSE: closing = true; break;
    case REFRESH: sample(); break;
    case SHOW_HELP:
        ciel_msgbox("Task Manager Help",
                    "Click a column to sort. F5 refreshes.\n"
                    "Tab: change view   Enter: properties\n"
                    "Del: end process   F10: menus\n"
                    "Memory includes private pages, graphics\n"
                    "and cache. Shared pages are separate.",
                    CIEL_MB_OK, CIEL_MB_ICON_INFO);
        break;
    case PAUSE:
        if (ciel_gui_timer(ui.handle, tm.paused ? 1000 : 0))
            break;
        tm.paused = !tm.paused;
        if (!tm.paused)
            sample();
        break;
    case PRIVATE:
        tm.private_only = !tm.private_only;
        sort_rows();
        break;
    case TREE:
        tm.tree_view = !tm.tree_view;
        sort_rows();
        reveal();
        break;
    case SHOW_PROPERTIES:
    case END:
    case END_TREE:
        if ((tm.tab != APPS && tm.tab != PROCESSES) || tm.selected < 0 || tm.selected >= tm.count ||
            tm.rows[tm.selected].is_header)
            break;
        if (id == END || id == END_TREE) {
            const row_t *r = &tm.rows[tm.selected];
            unsigned pid = r->info.pid;
            if (pid == tm.self) {
                tm.message = "Use File > Close to exit Task Manager";
                break;
            }
            bool tree = id == END_TREE || tm.tab == APPS;
            char body[192];
            size_t n = 0;
            ciel_strlcpy(body, tree ? "End application / process tree " : "End process ", sizeof(body));
            n = strlen(body);
            ciel_strlcpy(body + n, r->name, sizeof(body) - n);
            n = strlen(body);
            ciel_strlcpy(body + n,
                         tree
                             ? " and its child processes?\n\nUnsaved work in these processes will be lost."
                             : "?\n\nUnsaved work in this process will be lost.",
                         sizeof(body) - n);
            if (ciel_msgbox(tm.tab == APPS ? "End Task" : (tree ? "End Process Tree" : "End Process"),
                            body, CIEL_MB_ACCEPT | CIEL_MB_CANCEL,
                            CIEL_MB_ICON_WARNING) == CIEL_MB_ACCEPT) {
                int err = tree ? terminate_tree(pid) : ciel_terminate(pid);
                if (err < 0)
                    tm.message = "Could not end the process";
                sample();
            }
            break;
        }
        tm.modal = PROPERTIES;
        break;
    default:
        tm.tab = id - FIRST_TAB;
        tm.scroll = 0;
        if (tm.tab == DEVICES)
            sample_devices();
        if (tm.tab == APPS || tm.tab == PROCESSES) {
            sort_rows();
            reveal();
        }
        break;
    }
    v->dirty = true;
}

static void dialog_event(const ciel_gui_event_t *e)
{
    int result = ciel_dialog_event(manager_dialog(ui.width, ui.height), e);
    if (result == CIEL_DIALOG_CANCEL)
        tm.modal = NONE;
}

static void key(const ciel_gui_event_t *e)
{
    int n = visible_rows(ui.height);
    if (e->code == CIEL_KEY_ESCAPE)
        closing = true;
    else if (e->code == CIEL_KEY_F5 || e->ch == 'r' || e->ch == 'R')
        action(&ui, REFRESH, NULL);
    else if (e->code == CIEL_KEY_TAB || e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT) {
        bool back = e->code == CIEL_KEY_LEFT || (e->mods & CIEL_MOD_SHIFT);
        action(&ui, FIRST_TAB + (tm.tab + (back ? TABS - 1 : 1)) % TABS, NULL);
    } else if (e->code == CIEL_KEY_ENTER || e->code == CIEL_KEY_DELETE)
        action(&ui, e->code == CIEL_KEY_ENTER ? SHOW_PROPERTIES : END, NULL);
    else if (tm.tab == PROCESSES && tm.tree_view && tm.selected >= 0 &&
             (e->ch == ' ' || e->ch == '+' || e->ch == '-') &&
             tm.rows[tm.selected].has_children) {
        bool want = e->ch == '+' ? false : e->ch == '-' ? true : !tm.rows[tm.selected].collapsed;
        if (want != tm.rows[tm.selected].collapsed) {
            toggle_collapse(tm.rows[tm.selected].info.pid);
            reveal();
        }
    } else {
        int index = tm.tab == DEVICES ? tm.scroll : tm.selected;
        switch (e->code) {
        case CIEL_KEY_UP: index--; break;
        case CIEL_KEY_DOWN: index++; break;
        case CIEL_KEY_PAGEUP: index -= n; break;
        case CIEL_KEY_PAGEDOWN: index += n; break;
        case CIEL_KEY_HOME: index = 0; break;
        case CIEL_KEY_END: index = tm.tab == DEVICES ? tm.device_count : tm.count; break;
        default: return;
        }
        if (tm.tab == MEMORY) {
            if (e->code == CIEL_KEY_UP)
                tm.mem_selected = tm.mem_selected < 0 ? 7 : (tm.mem_selected + 7) % 8;
            else if (e->code == CIEL_KEY_DOWN)
                tm.mem_selected = tm.mem_selected < 0 ? 0 : (tm.mem_selected + 1) % 8;
            else if (e->code == CIEL_KEY_HOME)
                tm.mem_selected = 0;
            else if (e->code == CIEL_KEY_END)
                tm.mem_selected = 7;
        } else if (tm.tab == DEVICES)
            scroll_to(index);
        else if ((tm.tab == APPS || tm.tab == PROCESSES) && tm.count) {
            int dir = index >= tm.selected ? 1 : -1;
            if (index < 0) index = 0;
            if (index >= tm.count) index = tm.count - 1;
            while (index >= 0 && index < tm.count && tm.rows[index].is_header)
                index += dir;
            if (index < 0 || index >= tm.count || tm.rows[index].is_header) {
                index = dir > 0 ? tm.count - 1 : 0;
                while (index >= 0 && index < tm.count && tm.rows[index].is_header)
                    index -= dir;
            }
            if (index >= 0 && index < tm.count && !tm.rows[index].is_header) {
                tm.selected = index;
                reveal();
            }
        }
    }
}

static void click(int x, int y)
{
    int w = ui.width, bottom = (int)ui.height - FOOTER;
    if (y >= 31 && y < 57) {
        int tab = ciel_tab_at(tab_edges(w), TABS, x);
        if (tab >= 0)
            action(&ui, FIRST_TAB + tab, NULL);
        return;
    }
    if (tm.tab == MEMORY) {
        memory_click(x, y, w, ui.height);
        return;
    }
    bool proc_tab = tm.tab == APPS || tm.tab == PROCESSES;
    if (!proc_tab && tm.tab != DEVICES)
        return;
    if (y >= bottom + 14 && y < bottom + 42 && proc_tab) {
        int end = w - BUTTON - 10, props = end - BUTTON - BUTTON_GAP;
        if (x >= end && x < end + BUTTON)
            action(&ui, END, NULL);
        if (x >= props && x < props + BUTTON)
            action(&ui, SHOW_PROPERTIES, NULL);
    }
    if (y < TABLE || y >= bottom || x < 7 || x >= w - 6)
        return;
    if (x >= w - SCROLL - 6) {
        scroll_to(ciel_scrollbar_position(table_scrollbar(w, ui.height), y));
    } else if (proc_tab && y < TABLE + HEADER + 2) {
        for (int i = 0; i < COLUMNS; i++) {
            if (x >= column_x(w, i + 1))
                continue;
            tm.descending = tm.sort == i ? !tm.descending : i >= CPU;
            tm.sort = i;
            sort_rows();
            reveal();
            break;
        }
    } else if (proc_tab) {
        ciel_rows_t rows = {TABLE + HEADER + 2, ROW, tm.scroll, visible_rows(ui.height), tm.count};
        int row = ciel_row_at(rows, y);
        if (row >= 0 && !tm.rows[row].is_header) {
            tm.selected = row;
            if (tm.tab == PROCESSES && tm.tree_view && tm.rows[row].has_children) {
                int gx = column_x(w, NAME) + 6 + (int)tm.rows[row].depth * 16;
                if (x >= gx - 2 && x < gx + 14)
                    toggle_collapse(tm.rows[row].info.pid);
            }
        }
    }
}

static void handle(const ciel_gui_event_t *e)
{
    if (e->type == CIEL_GUI_TIMER) {
        if (!tm.paused) {
            int count = tm.count, modal = tm.modal;
            sample();
            if (modal || ui.width < 390 || ui.height < 260)
                ui.dirty = true;
            else if ((tm.tab != APPS && tm.tab != PROCESSES) || count != tm.count)
                ciel_widget_invalidate(&ui, 0, TABLE, ui.width, ui.height - TABLE);
            else {
                int rows = visible_rows(ui.height);
                if (rows > tm.count)
                    rows = tm.count;
                ciel_widget_invalidate(&ui, 7, TABLE + HEADER + 2, ui.width - SCROLL - 13, rows * ROW);
                ui.dirty_footer = FOOTER;
            }
        }
        return;
    }
    if (!tm.modal && ciel_widget_event(&ui, e))
        return;
    if (e->type == CIEL_GUI_MOUSE && (ui.width < 390 || ui.height < 260))
        return;
    if (e->type == CIEL_GUI_MOUSE && e->ch && !tm.modal) {
        scroll_to(tm.scroll - (int32_t)e->ch);
        ui.dirty = true;
        return;
    }
    if (e->type != CIEL_GUI_KEY &&
        !(e->type == CIEL_GUI_MOUSE && (e->code & CIEL_GUI_MOUSE_LEFT)))
        return;
    tm.message = NULL;
    if (tm.modal)
        dialog_event(e);
    else if (e->type == CIEL_GUI_KEY)
        key(e);
    else
        click(e->x, e->y);
    ui.dirty = true;
}

int main(void)
{
    bool roomy = ciel_widget_roomy();
    if (ciel_widget_open(&ui, "Task Manager", roomy ? 644 : 520, roomy ? 536 : 380) < 0)
        return 1;
    ui.on_paint = paint;
    ui.on_action = action;
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_DIALOG, (unsigned)(uintptr_t)"taskmgr");
    tm.selected = -1;
    tm.mem_selected = -1;
    tm.descending = true;
    tm.sort = CPU;
    tm.tree_view = true;
    tm.self = ciel_getpid();
    if (ciel_widget_menus(&ui, menus, sizeof(menus) / sizeof(menus[0])) ||
        ciel_gui_timer(ui.handle, 1000))
        return 1;
    sample();
    if (!tm.samples)
        return 1;
    while (!closing) {
        for (int i = 0; i < TABS; i++)
            view_items[i].checked = i == tm.tab;
        bool proc_sel = (tm.tab == APPS || tm.tab == PROCESSES) &&
                        tm.selected >= 0 && tm.selected < tm.count && !tm.rows[tm.selected].is_header;
        process_items[0].disabled = !proc_sel;
        process_items[1].disabled = !proc_sel || tm.rows[tm.selected].info.pid == tm.self;
        process_items[2].disabled = !proc_sel || tm.rows[tm.selected].info.pid == tm.self ||
                                    tm.tab != PROCESSES || !tm.rows[tm.selected].has_children;
        options[0].checked = tm.paused;
        options[1].checked = tm.private_only;
        options[2].checked = tm.tree_view;
        scroll_to(tm.scroll);
        ciel_gui_event_t event;
        if (ciel_widget_pump(&ui, &event) != 1 ||
            event.type == CIEL_GUI_CLOSE)
            break;
        handle(&event);
    }
    ciel_widget_close(&ui);
    return 0;
}
