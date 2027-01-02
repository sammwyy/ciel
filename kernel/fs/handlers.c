/* Session document policy. Only the catalog owns app records; queries return
 * snapshots so a refresh cannot invalidate a chooser's selection. */
#include <ciel/fs/catalog.h>
#include <ciel/mm/heap.h>
#include <ciel/kernel.h>
#include <ciel/fs/path.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>
#include <uapi/ciel/formats.h>

#define CONFIG_LIMIT 8192
static const char *const sections[] = { "", "[roles]", "[extensions]", "[mime]" };
static const unsigned config[] = { CIEL_PATH_USER_CONFIG, CIEL_PATH_CONFIG };
static const struct { const char *role, *id; } factory[] = {
    { "terminal", "org.ciel.terminal" }, { "file_manager", "org.ciel.explorer" },
    { "image_viewer", "org.ciel.image_viewer" }, { "media_player", "org.ciel.media_player" },
    { "text_editor", "org.ciel.editor" }, { "web_browser", "org.ciel.surftable" }
};

typedef struct {
    char ext[FS_NAME_MAX], mime[FS_NAME_MAX], role[FS_NAME_MAX];
} target_t;

void catalog_info(const app_entry_t *app, ciel_app_info_t *info)
{
    *info = (ciel_app_info_t){ .personal = app->personal, .graphical = app->exec != NULL };
    strlcpy(info->id, app->id, sizeof(info->id));
    strlcpy(info->name, app->name, sizeof(info->name));
    strlcpy(info->version, app->version, sizeof(info->version));
    strlcpy(info->icon, app->icon_name, sizeof(info->icon));
}

static const char *suffix_type(const char *ext)
{
    static const struct { const char *extensions, *mime; } types[] = {
        { "html,htm", "text/html" },
        { "sh", "text/x-shellscript" },
        { "txt,md,log,conf,c,h,ini,cfg,csv,json,xml,yml,yaml,toml,py,js,css,rs,cpp,hpp,asm,s,mk",
          "text/plain" }, { "bmp", "image/bmp" },
        { "jpg,jpeg", "image/jpeg" }, { "png", "image/png" }, { "webp", "image/webp" },
        { "wav", "audio/wav" }, { "ogg", "audio/ogg" },
        { "mp3", "audio/mpeg" }, { "flac", "audio/flac" }
    };
    for (unsigned i = 0; i < ARRAY_SIZE(types); i++)
        if (association_contains(types[i].extensions, ext))
            return types[i].mime;
    return "";
}

static int identify(const fs_node_t *file, target_t *t)
{
    const char *dot = strrchr(file->name, '.');
    if (dot && dot != file->name) {
        strcpy(t->ext, dot + 1);
        if (!association_key(CIEL_EXTENSION, t->ext))
            t->ext[0] = 0;
    }
    uint8_t prefix[64];
    size_t n = MIN(sizeof(prefix), file->size);
    if (n && !fs_read_at(file, 0, prefix, n))
        return CIEL_APP_IO;
    fs_node_t *index;
    if (!fs_resolve(fs_root(), "/system/registry/libraries.idx", &index) &&
        index->size <= 32 * sizeof(ciel_format_t) && !(index->size % sizeof(ciel_format_t))) {
        for (unsigned pos = 0; pos < index->size; pos += sizeof(ciel_format_t)) {
            ciel_format_t r;
            if (!fs_read_at(index, pos, &r, sizeof(r)))
                break;
            if (r.version != 1 || r.abi != 1 || !(r.capabilities & 1) ||
                !r.length || r.length > sizeof(r.signature) || r.offset + r.length > n ||
                memcmp(prefix + r.offset, r.signature, r.length) ||
                r.mime[sizeof(r.mime) - 1] || !association_key(CIEL_MIME, r.mime))
                continue;
            /* RIFF alone does not distinguish audio from WebP or video. */
            if (!strcmp(r.mime, "audio/wav") && (n < 12 || memcmp(prefix + 8, "WAVE", 4)))
                continue;
            strcpy(t->mime, r.mime);
            const char *hint = suffix_type(t->ext);
            if (*hint && strcmp(hint, t->mime))
                t->ext[0] = 0;
            break;
        }
    }
    return 0;
}

static int target(unsigned kind, const char *key, target_t *t)
{
    *t = (target_t){0};
    if (!key || !*key)
        return CIEL_APP_INVALID;
    if (kind == CIEL_DOCUMENT) {
        fs_node_t *file;
        if (fs_walk(fs_root(), key, true, &file))
            return CIEL_APP_IO;
        if (file->type == FS_DIR) {
            strcpy(t->role, "file_manager");
            return 0;
        }
        int error = identify(file, t);
        if (error)
            return error;
    } else {
        char *field = kind == CIEL_ROLE ? t->role : kind == CIEL_MIME ? t->mime : t->ext;
        if (kind == CIEL_EXTENSION && *key == '.')
            key++;
        if (strlcpy(field, key, FS_NAME_MAX) >= FS_NAME_MAX || !association_key(kind, field))
            return CIEL_APP_INVALID;
    }
    if (!*t->mime)
        strcpy(t->mime, suffix_type(t->ext));
    if (!strcmp(t->mime, "text/html"))
        strcpy(t->role, "web_browser");
    else if (!strcmp(t->mime, "text/x-shellscript"))
        strcpy(t->role, "terminal");
    else if (!strncmp(t->mime, "text/", 5))
        strcpy(t->role, "text_editor");
    else if (!strncmp(t->mime, "image/", 6))
        strcpy(t->role, "image_viewer");
    else if (!strncmp(t->mime, "audio/", 6))
        strcpy(t->role, "media_player");
    return 0;
}

static bool accepts(const app_entry_t *app, const target_t *t)
{
    if (!app)
        return false;
    bool match = *t->ext || *t->mime ?
        association_contains(app->extensions, t->ext) || association_contains(app->mime, t->mime) :
        association_contains(app->roles, t->role);
    return match && catalog_available(app);
}

static char *read_config(unsigned scope)
{
    fs_node_t *file;
    char path[FS_PATH_MAX];
    path_join(known_path(config[scope]), "defaults.conf", path, sizeof(path));
    fs_result_t result = fs_resolve(fs_root(), path, &file);
    if (result == FS_ERR_NOENT)
        return kcalloc(1, 1);
    if (result || file->type != FS_FILE || file->size > CONFIG_LIMIT)
        return NULL;
    size_t n = file->size;
    char *buf = kmalloc(n + 1);
    if (!buf)
        return NULL;
    buf[n] = 0;
    if ((n && !fs_read_at(file, 0, buf, n)) || strlen(buf) != n) {
        kfree(buf);
        return NULL;
    }
    return buf;
}

typedef struct {
    const char *next, *start;
    unsigned kind;
    char key[FS_NAME_MAX], id[FS_NAME_MAX];
} line_t;

/* Preserve raw lines, including unknown sections, comments and CRLF. */
static bool next_line(line_t *line)
{
    const char *p = line->start = line->next;
    if (!*p)
        return false;
    const char *end = strchr(p, '\n');
    if (!end)
        end = p + strlen(p);
    line->next = end + (*end != 0);
    if (end > p && end[-1] == '\r')
        end--;
    line->key[0] = line->id[0] = 0;
    if (*p == '[') {
        line->kind = 0;
        for (unsigned i = 1; i < ARRAY_SIZE(sections); i++)
            if (strlen(sections[i]) == (size_t)(end - p) && !strncmp(p, sections[i], end - p))
                line->kind = i;
    } else if (line->kind) {
        const char *eq = p;
        while (eq < end && *eq != '=')
            eq++;
        if (eq < end && eq - p < FS_NAME_MAX && end - eq <= FS_NAME_MAX) {
            memcpy(line->key, p, eq - p);
            line->key[eq - p] = 0;
            if (association_key(line->kind, line->key)) {
                memcpy(line->id, eq + 1, end - eq - 1);
                line->id[end - eq - 1] = 0;
            } else
                line->key[0] = 0;
        }
    }
    return true;
}

static const app_entry_t *preferred(const target_t *t)
{
    for (unsigned scope = 0; scope < ARRAY_SIZE(config); scope++) {
        char *buf = read_config(scope);
        if (!buf)
            continue;
        const app_entry_t *best = NULL;
        unsigned priority = 0;
        line_t line = { .next = buf };
        while (next_line(&line)) {
            if (!*line.id)
                continue;
            const char *key = line.kind == CIEL_EXTENSION ? t->ext :
                              line.kind == CIEL_MIME ? t->mime : t->role;
            unsigned rank = line.kind == CIEL_EXTENSION ? 3 : line.kind == CIEL_MIME ? 2 : 1;
            if (rank <= priority || strcmp(key, line.key))
                continue;
            const app_entry_t *app = catalog_find(line.id);
            if (accepts(app, t) && (!scope || !app->personal) &&
                (line.kind != CIEL_ROLE || association_contains(app->roles, key))) {
                best = app;
                priority = rank;
            }
        }
        kfree(buf);
        if (best)
            return best;
    }
    for (unsigned i = 0; i < ARRAY_SIZE(factory); i++)
        if (!strcmp(factory[i].role, t->role)) {
            const app_entry_t *app = catalog_find(factory[i].id);
            if (accepts(app, t) && association_contains(app->roles, t->role))
                return app;
        }
    return NULL;
}

int handler_query(unsigned kind, const char *key, unsigned index,
                  const char *explicit_id, ciel_handler_t *out)
{
    /* Explicit one-time choice only. Never change default resolution or
     * allow an incompatible app to register a permanent association. */
    if (kind == CIEL_OTHER_APPS && index != CIEL_DEFAULT_HANDLER && !explicit_id) {
        size_t count;
        const app_entry_t *apps = catalog_entries(&count);
        for (size_t i = 0; i < count; i++)
            if (apps[i].exec && catalog_available(&apps[i]) && !index--) {
                *out = (ciel_handler_t){.kind = CIEL_OTHER_APPS};
                catalog_info(&apps[i], &out->app);
                return 1;
            }
        return 0;
    }
    target_t t;
    int error = target(kind, key, &t);
    if (error)
        return error;
    bool resolve = index == CIEL_DEFAULT_HANDLER;
    const app_entry_t *choice = NULL;
    if (explicit_id) {
        choice = catalog_find(explicit_id);
        if (!accepts(choice, &t))
            return choice && choice->compatibility ? choice->compatibility : CIEL_APP_UNSUPPORTED;
    } else if (resolve)
        choice = preferred(&t);
    if (!choice) {
        size_t count;
        const app_entry_t *apps = catalog_entries(&count);
        for (int personal = 1; personal >= 0; personal--) {
            for (size_t i = 0; i < count; i++) {
                if (apps[i].personal != personal || !accepts(&apps[i], &t))
                    continue;
                if (resolve) {
                    if (choice)
                        return CIEL_APP_AMBIGUOUS;
                    choice = &apps[i];
                } else if (!index--) {
                    choice = &apps[i];
                    break;
                }
            }
            if (choice && !resolve)
                break;
        }
    }
    if (!choice)
        return resolve ? CIEL_APP_UNSUPPORTED : 0;
    *out = (ciel_handler_t){0};
    catalog_info(choice, &out->app);
    bool extension = *t.ext && (association_contains(choice->extensions, t.ext) ||
                                !strcmp(suffix_type(t.ext), t.mime));
    out->kind = extension ? CIEL_EXTENSION : *t.mime ? CIEL_MIME : CIEL_ROLE;
    strcpy(out->key, extension ? t.ext : *t.mime ? t.mime : t.role);
    return 1;
}

int handler_list(unsigned index, ciel_handler_t *out)
{
    char *buf = read_config(0);
    if (!buf)
        return CIEL_APP_IO;
    int result = 0;
    line_t line = { .next = buf };
    while (next_line(&line))
        if (*line.id && !index--) {
            *out = (ciel_handler_t){ .kind = line.kind };
            strcpy(out->key, line.key);
            strcpy(out->app.id, line.id);
            result = 1;
            break;
        }
    kfree(buf);
    return result;
}

int handler_set(unsigned kind, const char *key, const char *id)
{
    target_t t;
    if (kind == CIEL_DOCUMENT || target(kind, key, &t))
        return CIEL_APP_INVALID;
    if (id && !accepts(catalog_find(id), &t))
        return CIEL_APP_UNSUPPORTED;
    key = kind == CIEL_EXTENSION ? t.ext : kind == CIEL_MIME ? t.mime : t.role;
    char *buf = read_config(0);
    if (!buf)
        return CIEL_APP_IO;
    char *copy = kmalloc(strlen(buf) + 2 * FS_NAME_MAX + 32);
    if (!copy) {
        kfree(buf);
        return CIEL_APP_FAILED;
    }
    line_t line = { .next = buf };
    size_t used = 0;
    bool found = false;
    while (next_line(&line)) {
        if (line.kind == kind && !strcmp(key, line.key))
            continue;
        size_t len = line.next - line.start;
        memcpy(copy + used, line.start, len);
        used += len;
        if (id && !found && line.kind == kind && *line.start == '[') {
            if (copy[used - 1] != '\n')
                copy[used++] = '\n';
            used += ksnprintf(copy + used, 2 * FS_NAME_MAX + 2, "%s=%s\n", key, id);
            found = true;
        }
    }
    if (id && !found) {
        if (used && copy[used - 1] != '\n')
            copy[used++] = '\n';
        used += ksnprintf(copy + used, 2 * FS_NAME_MAX + 24, "%s\n%s=%s\n", sections[kind], key, id);
    }
    int result = 0;
    if (used > CONFIG_LIMIT)
        result = CIEL_APP_IO;
    else if (used != strlen(buf) || memcmp(buf, copy, used)) {
        fs_node_t *file, *dir;
        if (fs_mkdir_p(fs_root(), known_path(config[0]), &dir) ||
            fs_touch(dir, "defaults.conf", &file) || file->vnode.multiple_links ||
            fs_write_at(file, 0, copy, used) || (file->size > used && fs_truncate(file, used)))
            result = CIEL_APP_IO;
    }
    kfree(copy);
    kfree(buf);
    return result;
}
