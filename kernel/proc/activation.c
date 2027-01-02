#include "internal.h"
#include <ciel/mm/heap.h>
#include <arch/lapic.h>
#include <ciel/fs/path.h>
#include <ciel/fs/recent.h>
#include <ciel/gfx/graphics.h>
#include <ciel/sched/smp.h>
#include <ciel/sched/thread.h>
#include <ciel/user_window.h>

/* A single pending document belongs to the process, not the lossy mouse
 * queue. A second sender gets BUSY until the owner consumes the first. */
bool process_activation_event(uint32_t pid)
{
    if (!proc_current || proc_current->pid != pid || !proc_current->activation || proc_current->activation_notified)
        return false;
    proc_current->activation_notified = true;
    return true;
}

int process_activation(char *out, unsigned capacity)
{
    if (!proc_current->activation || !proc_current->activation_notified ||
        strlen(proc_current->activation) >= capacity)
        return -1;
    strcpy(out, proc_current->activation);
    kfree(proc_current->activation);
    proc_current->activation = NULL;
    return 0;
}

static int reactivate(process_t *p, const app_entry_t *app, const char *cwd,
                      int argc, const char *const argv[])
{
    char *pending = NULL;
    if (argc > 1) {
        if (argc != 2 || (!app->extensions && !app->mime) || !argv[1] || !*argv[1])
            return CIEL_APP_REFUSED;
        if (p->activation)
            return CIEL_APP_BUSY;
        char path[FS_PATH_MAX];
        path_join(cwd, argv[1], path, sizeof(path));
        if (!*path || !(pending = kstrdup(path)))
            return CIEL_APP_FAILED;
    }
    if (!display_dev_active()) {
        kfree(pending);
        return CIEL_APP_BUSY;
    }
    if (pending) {
        p->activation = pending;
        p->activation_notified = true;
    }
    display_dev_post_event(CIEL_SEVT_ACTIVATE, p->pid, pending ? 1u : 0u, 0);
    if (pending)
        process_gui_wake(p->pid);
    return CIEL_APP_ACTIVATED;
}

static int start_image(fs_node_t *file, const char *cwd, int argc, const char *const argv[],
                 const ciel_spawn_io_t *io, bool separate)
{
    if (!file || file->type != FS_FILE || !fs_size(file) ||
        argc < 1 || argc > 16 || !argv || thread_current() ||
        lapic_id() != smp_bsp_apic_id())
        return -1;
    const app_entry_t *app = catalog_owner(file);
    if (app && app->compatibility)
        return app->compatibility;
    bool graphical = app && app->single_instance && catalog_desktop(app) == file;
    if (graphical) {
        const char *key = NULL;
        if (app->instance_by_argument && argc > 1) {
            if (argc != 2 || !argv[1] || !*argv[1] || strlen(argv[1]) >= FS_NAME_MAX)
                return CIEL_APP_REFUSED;
            key = argv[1];
        } else if (argc > 1 && (argc != 2 || (!app->extensions && !app->mime)))
            return CIEL_APP_REFUSED;
        fs_node_t *bundle;
        if (fs_resolve(fs_root(), app->bundle, &bundle))
            return CIEL_APP_FAILED;
        /* The BSP owns the only login session and publishes READY before
         * returning a PID. Never use a remembered PID or a CLI helper. */
        for (unsigned i = 0; i < proc_slots; i++) {
            process_t *p = proc_table[i];
            if (p->state != PROCESS_UNUSED && p->state != PROCESS_EXITED &&
                p->graphical_entry && p->bundle == bundle && !strcmp(p->app_id, app->id) &&
                !strcmp(p->instance_key ? p->instance_key : "", key ? key : ""))
                return reactivate(p, app, cwd, key ? 1 : argc, argv);
        }
    }
    fs_hold(file);
    file->pins++;
    int pid = proc_spawn_image(file, cwd, argc, argv, app, graphical, io, separate);
    file->pins--;
    fs_drop(file);
    return pid;
}

static int start(fs_node_t *file, const char *cwd, int argc, const char *const argv[],
                 const ciel_spawn_io_t *io, bool separate)
{
    int pid = start_image(file, cwd, argc, argv, io, separate);
    if (pid >= 0 && argc == 2 && argv[1] && *argv[1]) {
        const app_entry_t *app = catalog_owner(file);
        if (app && (app->extensions || app->mime) && catalog_desktop(app) == file) {
            char path[FS_PATH_MAX];
            path_join(cwd, argv[1], path, sizeof(path));
            recent_record(path);
        }
    }
    return pid;
}

int process_spawn(fs_node_t *file, const char *cwd, int argc, const char *const argv[])
{
    return start(file, cwd, argc, argv, NULL, false);
}

int process_spawn_io(fs_node_t *file, const char *cwd, int argc, const char *const argv[],
                     const ciel_spawn_io_t *io)
{
    return start(file, cwd, argc, argv, io, false);
}

int process_launch(const char *id, const char *cwd, const char *argument)
{
    const app_entry_t *app = catalog_find(id);
    if (!app || !app->exec)
        return CIEL_APP_INVALID;
    if (app->compatibility)
        return app->compatibility;
    if (!desktop_available())
        return CIEL_APP_NO_GUI;
    const char *argv[] = { app->id, argument };
    fs_node_t *file = catalog_desktop(app);
    if (!file)
        return catalog_available(app) ? CIEL_APP_ELF : CIEL_APP_FAILED;
    /* Opening a document is not a terminal job. Keep wait ownership, but
     * don't retain a pipe writer or discard the editor on PTY hangup. */
    int result = start(file, cwd, argument ? 2 : 1, argv, NULL, true);
    return result == -1 ? CIEL_APP_FAILED : result;
}

int process_open(const char *cwd, unsigned kind, const char *key,
                 const char *id, const char *argument)
{
    char path[FS_PATH_MAX];
    if (kind == CIEL_DOCUMENT) {
        if (!key || !*key || argument)
            return CIEL_APP_INVALID;
        path_join(cwd, key, path, sizeof(path));
        if (!*path)
            return CIEL_APP_INVALID;
        argument = key = path;
        fs_node_t *dir;
        if (fs_walk(fs_root(), path, true, &dir) || !fs_path(dir, path, sizeof(path)))
            return CIEL_APP_IO;
        if (!id && dir->type == FS_DIR) {
            const app_entry_t *app = catalog_owner(dir);
            if (app && app->exec && !strcmp(app->bundle, path))
                return process_launch(app->id, cwd, NULL);
        }
    } else if (kind != CIEL_ROLE)
        return CIEL_APP_INVALID;
    ciel_handler_t handler;
    int result = handler_query(kind, key, CIEL_DEFAULT_HANDLER, id, &handler);
    if (result != 1)
        return result;
    return process_launch(handler.app.id, cwd, argument);
}
