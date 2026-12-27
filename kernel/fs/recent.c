#include <ciel/fs/catalog.h>
#include <ciel/fs/path.h>
#include <ciel/fs/recent.h>
#include <ciel/lib/string.h>
#include <ciel/mm/heap.h>

static void history_path(char *path)
{
    path_join(known_path(CIEL_PATH_USER_CONFIG), "recent-files", path, FS_PATH_MAX);
}

static bool document(const char *path)
{
    fs_node_t *file;
    return *path == '/' && !fs_resolve(fs_root(), path, &file) && file->type == FS_FILE;
}

/* Store only paths. The default handler may have changed since the last open. */
static bool save(const recent_files_t *list)
{
    char path[FS_PATH_MAX];
    history_path(path);
    if (!list->count)
        return recent_clear();
    return !fs_write_path(fs_root(), path, list->paths, list->count * FS_PATH_MAX, false);
}

recent_files_t *recent_load(void)
{
    recent_files_t *list = kcalloc(1, sizeof(*list));
    if (!list)
        return NULL;
    char path[FS_PATH_MAX];
    history_path(path);
    fs_node_t *file;
    if (fs_resolve(fs_root(), path, &file) || file->type != FS_FILE ||
        file->size > sizeof(list->paths) || file->size % FS_PATH_MAX ||
        !fs_read_at(file, 0, list->paths, file->size))
        return list;
    unsigned count = file->size / FS_PATH_MAX;
    for (unsigned i = 0; i < count; i++) {
        char *p = list->paths[i];
        if (!p[FS_PATH_MAX - 1] && document(p)) {
            if (i != list->count)
                memcpy(list->paths[list->count], p, FS_PATH_MAX);
            list->count++;
        }
    }
    if (list->count != count)
        save(list);
    return list;
}

void recent_record(const char *path)
{
    if (!document(path))
        return;
    recent_files_t *list = recent_load();
    if (!list)
        return;
    unsigned n = 0;
    while (n < list->count && strcmp(list->paths[n], path))
        n++;
    if (n == list->count && n < RECENT_LIMIT)
        list->count++;
    if (n == RECENT_LIMIT)
        n--;
    memmove(list->paths + 1, list->paths, n * FS_PATH_MAX);
    memset(list->paths[0], 0, FS_PATH_MAX);
    strlcpy(list->paths[0], path, FS_PATH_MAX);
    save(list);
    kfree(list);
}

bool recent_clear(void)
{
    char path[FS_PATH_MAX];
    history_path(path);
    fs_node_t *file;
    fs_result_t r = fs_resolve(fs_root(), path, &file);
    return r == FS_ERR_NOENT || (!r && file->type == FS_FILE && !fs_remove_node(file, false));
}
