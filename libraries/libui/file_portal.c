#include <ciel/file_dialog.h>
#include <ciel/string.h>

int ciel_portal_open(ciel_file_portal_t *p, unsigned mode, const char *directory,
                     const char *filter, const char *name)
{
    if (!p || p->pid || mode > CIEL_FILE_SAVE || !directory || *directory != '/' ||
        (name && strlen(name) >= CIEL_NAME_MAX))
        return CIEL_ERR_INVALID;
    int pair[2];
    int r = ciel_channel_create(pair);
    if (r)
        return r;
    char kind[] = {'0' + mode, 0};
    const char *args[] = {"/system/bin/file_dialog.elf", kind, directory,
                          filter ? filter : "", name ? name : ""};
    ciel_spawn_io_t io = {{pair[1], -1, -1}, -1};
    int pid = ciel_spawn_io(args[0], 5, args, &io);
    ciel_close(pair[1]);
    if (pid <= 0) {
        ciel_close(pair[0]);
        return pid ? pid : CIEL_ERR_INVALID;
    }
    p->pid = pid;
    p->channel = pair[0];
    p->mode = mode;
    p->selection.picked = 0;
    return 0;
}

int ciel_portal_beside(ciel_file_portal_t *p, unsigned mode, const char *document,
                       unsigned fallback, const char *filter)
{
    char dir[CIEL_PATH_MAX];
    const char *name = NULL;
    if (document && *document == '/') {
        if (ciel_strlcpy(dir, document, sizeof(dir)) >= sizeof(dir))
            return CIEL_ERR_NAME_TOO_LONG;
        unsigned start = strlen(dir);
        while (start > 1 && dir[start - 1] != '/')
            start--;
        if (mode == CIEL_FILE_SAVE)
            name = document + start;
        dir[start > 1 ? start - 1 : 1] = 0;
        ciel_dirent_t info;
        if (ciel_stat(dir, &info) == 1 && info.type == CIEL_DIRENT_DIR)
            return ciel_portal_open(p, mode, dir, filter, name);
    }
    if (ciel_path(fallback, NULL, dir, sizeof(dir)))
        ciel_strlcpy(dir, "/", sizeof(dir));
    return ciel_portal_open(p, mode, dir, filter, name);
}

static int collect(ciel_file_portal_t *p, int pid)
{
    ciel_message_t msg;
    if (ciel_message_receive(p->channel, &msg) != 1 || msg.descriptor < 0)
        return CIEL_ERR_IO;
    int fd = msg.descriptor;
    ciel_file_selection_t *data = NULL;
    if (msg.sender_pid == (unsigned)pid && ciel_shared_size(fd) == sizeof(*data))
        data = ciel_shared_map(fd, CIEL_MAP_READ);
    ciel_close(fd);
    if (!data)
        return CIEL_ERR_IO;
    p->selection = *data;
    ciel_shared_unmap(data);
    const ciel_file_selection_t *s = &p->selection;
    if (!s->picked || s->picked > CIEL_FILE_PICKS || *s->directory != '/' ||
        s->directory[CIEL_PATH_MAX - 1] || (s->picked > 1 && p->mode != CIEL_FILE_MULTI) ||
        (s->folder_result && (s->picked != 1 ||
         (p->mode != CIEL_FILE_MULTI && p->mode != CIEL_FILE_FOLDER))))
        return CIEL_ERR_INVALID;
    for (unsigned i = 0; !s->folder_result && i < s->picked; i++) {
        const char *name = s->picks[i];
        if (!*name || name[CIEL_NAME_MAX - 1] ||
            !strcmp(name, ".") || !strcmp(name, ".."))
            return CIEL_ERR_INVALID;
        for (; *name; name++)
            if (*name == '/')
                return CIEL_ERR_INVALID;
    }
    return CIEL_DIALOG_ACCEPT;
}

int ciel_portal_poll(ciel_file_portal_t *p)
{
    if (!p || p->pid <= 0)
        return CIEL_ERR_INVALID;
    int status;
    int pid = ciel_wait_poll(p->pid, &status);
    if (!pid)
        return CIEL_DIALOG_WAIT;
    int result = CIEL_ERR_IO;
    if (pid == p->pid)
        result = status == 0 ? collect(p, pid) : status == 1 ? CIEL_DIALOG_CANCEL : CIEL_ERR_IO;
    ciel_close(p->channel);
    p->pid = 0;
    if (result != CIEL_DIALOG_ACCEPT)
        p->selection.picked = 0;
    return result;
}

int ciel_portal_result(const ciel_file_portal_t *p, unsigned index, char *path, unsigned capacity)
{
    if (!p || index >= p->selection.picked)
        return CIEL_ERR_INVALID;
    return ciel_path_join(p->selection.directory,
                          p->selection.folder_result ? "." : p->selection.picks[index],
                          path, capacity);
}

void ciel_portal_cancel(ciel_file_portal_t *p)
{
    if (p && p->pid > 0) {
        ciel_close(p->channel);
        ciel_wait(p->pid, NULL);
        p->pid = 0;
    }
}
