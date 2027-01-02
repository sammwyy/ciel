#include "player.h"
#include <ciel/msgbox.h>
#include <ciel/string.h>

static ciel_widget_view_t ui;
player_t player;
static bool running = true, seek_drag, volume_drag;
static bool save_pending, library_changed;
static int last_click = -1;
static unsigned last_time, queue_position;

#define ITEM(label, action) {label, action, false, false}
static ciel_menu_item_t file_menu[] = {
    ITEM("Add file or folder...", ADD), ITEM("Save library  Ctrl+S", SAVE_LIBRARY), ITEM("Close", QUIT)
};
static ciel_menu_item_t edit_menu[] = {
    ITEM("Search", SEARCH), ITEM("Add to favorites", FAVORITE),
    ITEM("Add to queue", ENQUEUE), ITEM("Remove from view", REMOVE)
};
static ciel_menu_item_t playback_menu[] = {
    ITEM("Play / Pause", PLAY), ITEM("Stop", STOP), ITEM("Previous", PREVIOUS),
    ITEM("Next", NEXT), ITEM("Restart", RESTART), ITEM("Shuffle", SHUFFLE), ITEM("Repeat track", REPEAT)
};
static ciel_menu_item_t view_menu[] = {
    ITEM("Mini player  Ctrl+M", SWITCH), ITEM("Library", LIBRARY), ITEM("Folders", DIRECTORY)
};
static ciel_menu_item_t tools_menu[] = {
    ITEM("Bass", BASS), ITEM("Mid", MID), ITEM("Treble", TREBLE),
    ITEM("ReplayGain: Off", REPLAYGAIN), ITEM("Mute", MUTE), ITEM("Track info   Ctrl+I", INFO)
};
static const ciel_menu_item_t help_menu[] = {ITEM("Keyboard help", HELP)};
static const ciel_menu_t menus[] = {
    CIEL_MENU("File", file_menu), CIEL_MENU("Edit", edit_menu),
    CIEL_MENU("Playback", playback_menu), CIEL_MENU("View", view_menu),
    CIEL_MENU("Tools", tools_menu), CIEL_MENU("Help", help_menu)
};
#undef ITEM

static void update_menus(void)
{
    track_t *t = player.selected >= 0 ? &player.tracks[player.selected] : NULL;
    edit_menu[1].disabled = edit_menu[2].disabled = edit_menu[3].disabled = !t;
    edit_menu[1].label = t && t->favorite ? "Remove favorite" : "Add to favorites";
    edit_menu[2].label = t && t->queued ? "Remove from queue" : "Add to queue";
    playback_menu[5].checked = player.shuffle;
    playback_menu[6].checked = player.repeat;
    static const char *const labels[3][5] = {
        {"Bass     -6 dB", "Bass     -3 dB", "Bass      0 dB", "Bass     +3 dB", "Bass     +6 dB"},
        {"Mid      -6 dB", "Mid      -3 dB", "Mid       0 dB", "Mid      +3 dB", "Mid      +6 dB"},
        {"Treble   -6 dB", "Treble   -3 dB", "Treble    0 dB", "Treble   +3 dB", "Treble   +6 dB"}
    };
    for (int i = 0; i < 3; i++)
        tools_menu[i].label = labels[i][2 + player.bands[i] / 3];
    static const char *const modes[] = {"ReplayGain: Off", "ReplayGain: Track", "ReplayGain: Album"};
    tools_menu[3].label = modes[player.replaygain];
    tools_menu[4].checked = player.volume.muted;
    tools_menu[5].disabled = player.current < 0;
    view_menu[1].checked = player.category != FOLDERS;
    view_menu[2].checked = player.category == FOLDERS;
}

static void layout(bool mini)
{
    player.mini = mini;
    player.mode = BROWSE;
    volume_drag = seek_drag = false;
    player.split.dragging = false;
    ciel_widget_menus(&ui, mini ? NULL : menus, mini ? 0 : sizeof(menus) / sizeof(*menus));
    if (!mini)
        ciel_gui_hover(ui.handle, CIEL_GUI_SURFACE_MAX_HEIGHT);
}

static int selected_row(void)
{
    for (int i = 0; i < player.shown; i++)
        if (player.rows[i] == player.selected)
            return i;
    return -1;
}

static void scroll_to(int pos)
{
    int max = player.shown - visible_rows(ui.height);
    if (pos > max)
        pos = max;
    player.scroll = pos < 0 ? 0 : pos;
}

static void reveal(void)
{
    int pos = selected_row(), rows = visible_rows(ui.height);
    if (pos < player.scroll)
        scroll_to(pos);
    else if (pos >= player.scroll + rows)
        scroll_to(pos - rows + 1);
}

static void category(int id)
{
    player.category = id;
    player.sort = id == ARTISTS ? ARTIST : id == ALBUMS ? ALBUM : id == GENRES ? GENRE : TITLE;
    player.descending = false;
    player.query[0] = 0;
    player.mode = BROWSE;
    rebuild();
    reveal();
    ui.dirty = true;
}

static void invalidate_volume(void)
{
    int x = control_x(ui.width, MUTE);
    if (x >= 0)
        ciel_widget_invalidate(&ui, x, (int)ui.height - 31, 88, 23);
}

static void volume(int x)
{
    int value = (x - ((int)ui.width - 125)) * 100 / 64;
    player.volume.volume = value < 0 ? 0 : value > 100 ? 100 : value;
    player.volume.muted = 0;
    ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET, (unsigned)&player.volume);
    invalidate_volume();
}

static void action(ciel_widget_view_t *view, unsigned id, void *context)
{
    (void)context;
    track_t *t = player.selected < 0 ? NULL : &player.tracks[player.selected];
    view->dirty = true;
    player.notice = NULL;
    last_click = -1;
    switch (id) {
    case SWITCH: {
        bool mini = !player.mini, roomy = ciel_widget_roomy();
        if (ciel_gui_resize(view->handle, mini ? MINI_W : roomy ? 768 : 554,
                            mini ? MINI_H : roomy ? 574 : 420) == 0)
            layout(mini);
        else
            player.notice = "Not enough memory";
        break;
    }
    case PLAY: toggle_pause(); break;
    case STOP:
        close_track();
        player.finished = true;
        player.paused = false;
        player.played_frames = 0;
        break;
    case RESTART: start_track(player.current); break;
    case NEXT:
    case PREVIOUS: skip_track(id == NEXT ? 1 : -1, false); break;
    case SHUFFLE: player.shuffle = !player.shuffle; break;
    case REPEAT: player.repeat = !player.repeat; break;
    case EQ:
        if (player.bands[0] || player.bands[1] || player.bands[2])
            memset(player.bands, 0, sizeof(player.bands));
        else
            player.bands[0] = 3;
        break;
    case BASS:
    case MID:
    case TREBLE: {
        int *band = &player.bands[id - BASS];
        *band = *band == 6 ? -6 : *band + 3;
        break;
    }
    case REPLAYGAIN:
        player.replaygain = (player.replaygain + 1) % 3;
        player.gain_db = ciel_replaygain_db(&player.levels, player.replaygain);
        break;
    case MUTE:
        player.volume.muted = !player.volume.muted;
        ciel_ioctl(0, CIEL_IOCTL_AUDIO_SET, (unsigned)&player.volume);
        break;
    case LIBRARY: category(ALL); break;
    case DIRECTORY:
        player.folder = player.current >= 0 ? player.tracks[player.current].folder : 0;
        category(FOLDERS);
        break;
    case ADD: {
        char dir[CIEL_PATH_MAX];
        const char *filter = "mp3,flac,ogg,wav,m3u,m3u8,pls";
        if (player.picker.pid)
            break;
        if (player.picker.selection.directory[0])
            ciel_strlcpy(dir, player.picker.selection.directory, sizeof(dir));
        else if (ciel_path(CIEL_PATH_MUSIC, NULL, dir, sizeof(dir)))
            ciel_strlcpy(dir, "/", sizeof(dir));
        if (ciel_portal_open(&player.picker, CIEL_FILE_MULTI, dir, filter, NULL))
            player.notice = "Cannot open file dialog";
        break;
    }
    case SEARCH:
        player.mode = FIND;
        ciel_input_begin(&player.search, player.query, true);
        break;
    case FAVORITE:
        if (t && !toggle_favorite(t))
            player.notice = "Cannot update favorites";
        rebuild();
        break;
    case ENQUEUE:
        if (t)
            t->queued = t->queued ? 0 : ++queue_position;
        rebuild();
        break;
    case REMOVE:
        if (t && player.category != QUEUE && player.category != FAVORITES)
            library_changed = true;
        remove_track();
        break;
    case SAVE_LIBRARY:
        save_pending = scan_pending();
        if (save_pending)
            player.notice = "Save queued";
        else if (save_library()) {
            library_changed = false;
            player.notice = "Saved";
        } else
            player.notice = "Save failed";
        break;
    case HELP:
        ciel_msgbox("Music Player - Keyboard Help",
                    "Ctrl+M: Mini player / Library\n"
                    "Space: Pause / Resume\n"
                    "[ / ]: Previous / Next track\n"
                    "Arrows: Seek 5 sec / select track\n"
                    "Ctrl+F: Search    Ctrl+O: Add files\n"
                    "Tools: EQ / ReplayGain",
                    CIEL_MB_OK, CIEL_MB_ICON_INFO);
        break;
    case INFO:
        if (player.current >= 0) {
            if (player.mini)
                action(view, SWITCH, NULL);
            if (!player.mini)
                player.mode = DETAILS;
        }
        break;
    case QUIT: running = false; break;
    }
    reveal();
}

static void pick(void)
{
    int result = ciel_portal_poll(&player.picker);
    if (result == CIEL_DIALOG_WAIT)
        return;
    ui.dirty = true;
    if (result < 0)
        player.notice = "File dialog failed";
    if (result != CIEL_DIALOG_ACCEPT)
        return;
    int first = -1;
    for (unsigned n = 0; n < player.picker.selection.picked; n++) {
        char path[CIEL_PATH_MAX];
        int i = ciel_portal_result(&player.picker, n, path, sizeof(path)) ? -1 :
                add_selection(path, false, &queue_position);
        if (i < 0)
            player.notice = "Some files could not be added";
        else if (first < 0)
            first = i;
        else if (i != first)
            /* Tag sorting need not match the order chosen in the picker. */
            player.tracks[i].queued = ++queue_position;
    }
    if (first < 0)
        player.notice = "No supported tracks found or library full";
    else {
        const char *notice = player.notice;
        library_changed = true;
        start_track(first);
        player.notice = notice;
        category(ALL);
        send_samples();
    }
}

static void key(const ciel_gui_event_t *e)
{
    last_click = -1;
    unsigned ch = e->ch;
    if (ch >= 'A' && ch <= 'Z')
        ch += 'a' - 'A';
    if (player.mode == DETAILS) {
        player.mode = BROWSE;
        ui.dirty = true;
    } else if ((e->mods & CIEL_MOD_CTRL) && ch == 'm')
        action(&ui, SWITCH, NULL);
    else if ((e->mods & CIEL_MOD_CTRL) && ch == 's')
        action(&ui, SAVE_LIBRARY, NULL);
    else if ((e->mods & CIEL_MOD_CTRL) && ch == 'i')
        action(&ui, INFO, NULL);
    else if (player.mode == FIND) {
        if (e->code == CIEL_KEY_ESCAPE || e->code == CIEL_KEY_ENTER) {
            player.mode = BROWSE;
            if (e->code == CIEL_KEY_ESCAPE)
                player.query[0] = 0;
        } else
            ciel_input_event(&player.search, search_box(ui.width), player.query, sizeof(player.query), e);
        rebuild();
        ui.dirty = true;
    } else if (e->code == CIEL_KEY_ESCAPE) {
        if (*player.query && !player.mini) {
            player.query[0] = 0;
            rebuild();
            ui.dirty = true;
        } else
            running = false;
    } else if (ch == 'o' && (e->mods & CIEL_MOD_CTRL))
        action(&ui, ADD, NULL);
    else if (ch == 'd' && (e->mods & CIEL_MOD_CTRL))
        action(&ui, FAVORITE, NULL);
    else if (ch == 'o' || ch == 'm')
        action(&ui, SWITCH, NULL);
    else if (ch == ' ')
        action(&ui, PLAY, NULL);
    else if (ch == 'r')
        action(&ui, RESTART, NULL);
    else if (ch == '[' || ch == ']')
        action(&ui, ch == '[' ? PREVIOUS : NEXT, NULL);
    else if (e->code == CIEL_KEY_LEFT || e->code == CIEL_KEY_RIGHT) {
        unsigned delta = player.rate * 5, frame = player.played_frames;
        if (player.total_frames)
            seek_to(e->code == CIEL_KEY_LEFT ? (frame > delta ? frame - delta : 0) :
                    (player.total_frames - frame < delta ? player.total_frames : frame + delta));
        if (player.error)
            ui.dirty = true;
    } else if (!player.mini) {
        if (ch == 'f' && (e->mods & CIEL_MOD_CTRL))
            action(&ui, SEARCH, NULL);
        else if (e->code == CIEL_KEY_DELETE)
            action(&ui, REMOVE, NULL);
        else if (e->code == CIEL_KEY_ENTER && player.selected >= 0) {
            start_track(player.selected);
            ui.dirty = true;
        } else if (player.shown) {
            int pos = selected_row();
            if (e->code == CIEL_KEY_UP) pos--;
            if (e->code == CIEL_KEY_DOWN) pos++;
            if (e->code == CIEL_KEY_HOME) pos = 0;
            if (e->code == CIEL_KEY_END) pos = player.shown - 1;
            if (pos >= 0 && pos < player.shown) {
                player.selected = player.rows[pos];
                reveal();
                ui.dirty = true;
            }
        }
    }
}

static void mouse(const ciel_gui_event_t *e)
{
    int x = e->x, y = e->y, w = ui.width, h = ui.height, side = side_width(w);
    if (player.mode == FIND && ciel_input_event(&player.search, search_box(w),
                                               player.query, sizeof(player.query), e)) {
        ui.dirty = true;
        return;
    }
    if (e->ch && !player.mini) {
        scroll_to(player.scroll + ((int32_t)e->ch > 0 ? -3 : 3));
        ui.dirty = true;
        return;
    }
    bool released = (e->mods >> 8) & CIEL_GUI_MOUSE_LEFT;
    if (seek_drag && released) {
        int border = seek_left() + SEEK_KNOB / 2;
        unsigned span = w - 2 * border;
        unsigned point = x < border ? 0 : x > w - border ? span : (unsigned)(x - border);
        seek_drag = false;
        if (player.total_frames)
            seek_to(player.total_frames / span * point + (player.total_frames % span) * point / span);
        if (player.error)
            ui.dirty = true;
    }
    if (volume_drag && (released || (e->mods & CIEL_GUI_MOUSE_LEFT))) {
        volume(x);
        volume_drag = !released;
    }
    if (!(e->code & CIEL_GUI_MOUSE_LEFT))
        return;
    if (player.mode == DETAILS) {
        player.mode = BROWSE;
        ui.dirty = true;
        return;
    }
    if (player.mode == FIND) {
        player.mode = BROWSE;
        ui.dirty = true;
    }
    if (player.mini && x >= 7 && x < 62 && y < h - FOOT) {
        action(&ui, INFO, NULL);
        return;
    }
    if (y >= h - FOOT) {
        if (y >= h - 55 && y < h - 36 && x >= seek_left() && x < w - seek_left())
            seek_drag = true;
        else if (y >= h - 31 && y < h - 8) {
            if (w >= 360 && x >= w - 128 && x < w - 57) {
                volume_drag = true;
                volume(x);
                return;
            }
            for (int i = PREVIOUS; i <= SWITCH; i++) {
                int left = control_x(w, i);
                if (left >= 0 && x >= left && x < left + (i == MUTE ? 20 : w < 330 ? 28 : 33)) {
                    action(&ui, i, NULL);
                    return;
                }
            }
        }
        return;
    }
    if (player.mini)
        return;
    int edges[TIME+2];
    if (x < side) {
        if (y < BAR + 32)
            action(&ui, x < side / 2 ? LIBRARY : DIRECTORY, NULL);
        else {
            bool folders = player.category == FOLDERS;
            for (int i = 0; i < (folders ? player.folder_count : FOLDERS); i++) {
                if (y >= sidebar_y(i) && y < sidebar_y(i) + 24) {
                    if (folders)
                        player.folder = i;
                    category(folders ? FOLDERS : i);
                    break;
                }
            }
        }
    } else if (y < LIST_Y - 24) {
        if (x >= side + 10 && x < side + 72)
            action(&ui, ADD, NULL);
        else if (x >= side + 82 && x < side + 166)
            action(&ui, REMOVE, NULL);
        else if (x >= w - 168 && x >= side + 176) {
            action(&ui, SEARCH, NULL);
            ciel_input_event(&player.search, search_box(w), player.query, sizeof(player.query), e);
        }
    } else if (x >= w - 17) {
        scroll_to(ciel_scrollbar_position(track_scrollbar(w, h), y));
        ui.dirty = true;
    } else if (y < LIST_Y) {
        int col = ciel_grid_column(track_grid(w, h, edges), x);
        if (col < 0)
            return;
        if (col == ALBUM && player.category == GENRES)
            col = GENRE;
        player.descending = player.sort == col && !player.descending;
        player.sort = col;
        rebuild();
        reveal();
        ui.dirty = true;
    } else {
        ciel_cell_t cell;
        if (!ciel_grid_hit(track_grid(w, h, edges), x, y, &cell))
            return;
        player.selected = player.rows[cell.row];
        ciel_load_info_t clock = {0};
        ciel_loadinfo(&clock);
        if (player.selected == last_click && clock.uptime_ms - last_time < 450) {
            start_track(player.selected);
            last_click = -1;
        } else {
            last_time = clock.uptime_ms;
            last_click = player.selected;
        }
        ui.dirty = true;
    }
}

int main(int argc, char **argv)
{
    char path[CIEL_PATH_MAX];
    ciel_dirent_t entry;
    if (argc > 1 && ciel_path(CIEL_PATH_CWD, argv[1], path, sizeof(path)) < 0)
        return 1;
    bool mini = argc > 1 && ciel_stat(path, &entry) == 1 && entry.type == CIEL_DIRENT_FILE;
    bool roomy = ciel_widget_roomy();
    player.current = player.selected = -1;
    player.finished = true;
    if (ciel_widget_open(&ui, "Music Player", mini ? MINI_W : roomy ? 768 : 554,
                         mini ? MINI_H : roomy ? 574 : 420) < 0)
        return 1;
    ui.on_action = action;
    ui.on_paint = paint;
    /* Let queued commands (notably Save during discovery) run before close
     * tears down the surface and discards unread input. */
    ciel_ioctl(0, CIEL_IOCTL_WINDOW_CONFIRM_CLOSE, ui.handle);
    ciel_gui_tray(&(ciel_tray_item_t){
        .handle = ui.handle, .icon = "music", .tooltip = "Music Player", .command = "Play / Pause"
    });
    layout(mini);
    open_library(argc == 1);
    bool restored = player.count > 0;
    int first = resume_track(argc == 1);
    if (argc > 1) {
        first = add_selection(path, true, &queue_position);
        if (first >= 0)
            start_track(first);
        else if (!player.notice)
            player.notice = "No audio found";
    } else {
        restore_favorites();
        if (!restored && !ciel_path(CIEL_PATH_MUSIC, NULL, path, sizeof(path)))
            add_path(path, false);
    }
    send_samples();
    if (mini && first >= 0 && !queue_position)
        scan_folder(player.tracks[first].folder);
    rebuild();
    reveal();
    ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET, (unsigned)&player.volume);
    update_menus();
    if (ciel_widget_flush(&ui) < 0)
        running = false;
    unsigned shown_frames = player.played_frames;
    ciel_gui_event_t e;
    unsigned ticks = 0, interval = 0;
    while (running) {
        /* Idle players only need to notice external volume changes. */
        unsigned next = !scan_pending() && (player.paused || player.finished || player.error) ? 1000 : 40;
        if (next != interval) {
            if (ciel_gui_timer(ui.handle, next) < 0)
                break;
            interval = next;
            ticks = 0;
        }
        if (ciel_widget_read(&ui, &e) != 1 || e.type == CIEL_GUI_CLOSE ||
            e.type == CIEL_GUI_CLOSE_REQUEST)
            break;
        if (player.picker.pid)
            pick();
        if (e.type == CIEL_GUI_TRAY && e.code == CIEL_GUI_MOUSE_RIGHT) {
            action(&ui, PLAY, NULL);
        } else if (e.type == CIEL_GUI_TIMER) {
            bool done = player.finished;
            const char *error = player.error;
            int current = player.current;
            unsigned total = player.total_frames;
            send_samples();
            int before = player.count;
            if (scan_pending()) {
                if (scan_next()) {
                    extend_rows(before);
                    ui.dirty = true;
                } else if (!scan_pending())
                    ui.dirty = true;
            }
            if (save_pending && !scan_pending())
                action(&ui, SAVE_LIBRARY, NULL);
            if (current != player.current || error != player.error ||
                total != player.total_frames) {
                ui.dirty = true;
                reveal();
            } else if (done != player.finished) {
                ciel_widget_invalidate(&ui, control_x(ui.width, PLAY), (int)ui.height - 31, 33, 23);
                if (!player.mini) {
                    for (int i = 0; i < visible_rows(ui.height) && i + player.scroll < player.shown; i++)
                        if (player.rows[i + player.scroll] == current)
                            ciel_widget_invalidate(&ui, side_width(ui.width) + 7, LIST_Y + i * ROW + 2, 16, 16);
                }
            }
            if (interval == 1000 || ++ticks % 5 == 0) {
                ciel_audio_settings_t volume = player.volume;
                ciel_ioctl(0, CIEL_IOCTL_AUDIO_GET, (unsigned)&player.volume);
                if (memcmp(&volume, &player.volume, sizeof(volume)))
                    invalidate_volume();
            } else if (!ui.dirty && !ui.partial)
                continue;
        } else if (!player.mini && player.mode == BROWSE && ui.menu.open < 0 && !ui.popup.count &&
                   ciel_split_event(&player.split, player_split(ui.width, ui.height), &e)) {
            ui.dirty = true;
        } else if (e.type == CIEL_GUI_RESIZE) {
            ui.popup.count = 0;
            ciel_gui_size_t size;
            if (!ciel_gui_surface_size(ui.handle, &size)) {
                bool compact = size.height < 240 || size.width < 380;
                if (player.mini != compact)
                    layout(compact);
                if (size.width != ui.width || size.height != ui.height)
                    ui.dirty = true;
            }
        } else if (!player.mini && ui.menu.open < 0 &&
                   (player.mode == BROWSE || player.mode == FIND) &&
                   ciel_input_popup(&ui, &e, search_box(ui.width), &player.search,
                                    player.query, sizeof(player.query))) {
            if (player.mode != FIND)
                action(&ui, SEARCH, NULL);
            if (!ui.popup.count)
                rebuild();
        } else if (!ciel_widget_event(&ui, &e)) {
            if (e.type == CIEL_GUI_KEY)
                key(&e);
            else if (e.type == CIEL_GUI_MOUSE)
                mouse(&e);
        }
        /* A seek or unrelated input may repaint the slider between ticks. */
        if (!ui.dirty && shown_frames != player.played_frames)
            invalidate_position(&ui, shown_frames);
        if (ui.dirty || ui.partial || ui.dirty_header || ui.dirty_footer) {
            update_menus();
            if (ciel_widget_flush(&ui) < 0)
                break;
            shown_frames = player.played_frames;
        }
    }
    remember_track();
    close_track();
    bool save = save_pending || (argc == 1 && library_changed);
    if (save)
        while (scan_pending())
            scan_next();
    bool ok = !save || save_library();
    close_library();
    ciel_widget_close(&ui);
    return ok ? 0 : 1;
}
