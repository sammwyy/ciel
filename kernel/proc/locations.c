#include "internal.h"
#include <ciel/mm/heap.h>
#include <ciel/fs/path.h>
#include <ciel/lib/printf.h>

const char *process_cwd(void)
{
    return proc_current && proc_current->cwd ? proc_current->cwd : "/";
}

int process_chdir(const char *path)
{
    char absolute[FS_PATH_MAX];
    fs_node_t *dir;
    path_join(process_cwd(), path, absolute, sizeof(absolute));
    if (!proc_current || !*absolute)
        return CIEL_ERR_INVALID;
    fs_result_t r = fs_walk(fs_root(), absolute, true, &dir);
    if (r || dir->type != FS_DIR)
        return r ? fs_public_error(r) : CIEL_ERR_NOT_DIRECTORY;
    if (!fs_path(dir, absolute, sizeof(absolute)))
        return CIEL_ERR_NAME_TOO_LONG;
    char *copy = kstrdup(absolute);
    if (!copy)
        return CIEL_ERR_NO_MEMORY;
    kfree(proc_current->cwd);
    proc_current->cwd = copy;
    return 0;
}

fs_node_t *process_command(const char *name, int *error)
{
    *error = CIEL_APP_INVALID;
    fs_node_t *cwd = NULL;
    if (fs_resolve(fs_root(), process_cwd(), &cwd) != FS_OK && name &&
        *name != '/' && strchr(name, '/'))
        return NULL;
    return command_lookup(cwd ? cwd : fs_root(), name, error);
}

bool process_location(unsigned kind, const char *relative, char out[FS_PATH_MAX])
{
    if (kind == CIEL_COMMAND_PATH) {
        int error;
        return fs_path(process_command(relative, &error), out, FS_PATH_MAX) != 0;
    }
    if (kind == CIEL_PATH_CWD) {
        path_join(process_cwd(), relative, out, FS_PATH_MAX);
        return *out != 0;
    }
    if (relative && !fs_relative_path(relative))
        return false;
    const char *base = known_path(kind);
    if (!base) {
        if (!proc_current || !proc_current->bundle)
            return false;
        if (kind == CIEL_APP_ID)
            return !relative && strlcpy(out, proc_current->app_id, FS_PATH_MAX) < FS_PATH_MAX;
        if (kind == CIEL_APP_BUNDLE) {
            if (!fs_path(proc_current->bundle, out, FS_PATH_MAX))
                return false;
        } else {
            switch (kind) {
            case CIEL_APP_CONFIG: base = known_path(CIEL_PATH_USER_CONFIG); break;
            case CIEL_APP_DATA: base = known_path(CIEL_PATH_USER_DATA); break;
            case CIEL_APP_CACHE: base = known_path(CIEL_PATH_USER_CACHE); break;
            case CIEL_APP_GLOBAL_CONFIG: base = known_path(CIEL_PATH_CONFIG); break;
            case CIEL_APP_GLOBAL_DATA: base = "/data"; break;
            default: return false;
            }
            if (ksnprintf(out, FS_PATH_MAX, "%s/apps/%s", base, proc_current->app_id)
                    >= FS_PATH_MAX || fs_mkdir_p(fs_root(), out, NULL) != FS_OK)
                return false;
        }
    } else {
        strlcpy(out, base, FS_PATH_MAX);
    }
    if (relative) {
        size_t used = strlen(out);
        if (used + 1 + strlen(relative) >= FS_PATH_MAX)
            return false;
        out[used++] = '/';
        strcpy(out + used, relative);
    }
    return true;
}
