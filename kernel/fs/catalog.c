/* BSP-owned installation index. Strings point into one private, tokenized
 * copy per manifest; never retain pointers into editable ramfs files. */
#include <ciel/fs/catalog.h>
#include <ciel/proc/elf.h>
#include <ciel/mm/heap.h>
#include <ciel/kernel.h>
#include <ciel/lib/printf.h>
#include <ciel/lib/string.h>

static app_entry_t *entries;
static size_t count;
static uint32_t generation;

static void dispose(app_entry_t *app)
{
    while (app->commands) {
        app_command_t *cmd = app->commands;
        app->commands = cmd->next;
        kfree(cmd);
    }
    kfree(app->storage);
    kfree(app->icon_key);
}

static bool token(const char *s, bool id)
{
    if (!s || !*s || strlen(s) >= FS_NAME_MAX || (id && !strchr(s, '.')))
        return false;
    bool start = true;
    for (; *s; s++) {
        bool alnum = (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') ||
                     (!id && *s >= 'A' && *s <= 'Z');
        if (!alnum && (start || (*s != '.' && *s != '-' && *s != '_' &&
                                  (id || *s != '+'))))
            return false;
        start = *s == '.';
    }
    return !start;
}

bool association_key(unsigned kind, char *key)
{
    if (kind < CIEL_ROLE || kind > CIEL_MIME || !*key || strlen(key) >= FS_NAME_MAX)
        return false;
    bool slash = false;
    for (char *p = key; *p; p++) {
        if (*p >= 'A' && *p <= 'Z')
            *p += 'a' - 'A';
        if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9'))
            continue;
        if (p == key || p[-1] == '/')
            return false;
        if (*p == '/' && kind == CIEL_MIME && !slash && p[1])
            slash = true;
        else if (!strchr(kind == CIEL_MIME ? "-_+." : "-_+", *p))
            return false;
    }
    return kind != CIEL_MIME || slash;
}

bool association_contains(const char *list, const char *key)
{
    if (!key || !*key)
        return false;
    size_t n = strlen(key);
    while (list) {
        if (!strncmp(list, key, n) && (!list[n] || list[n] == ','))
            return true;
        list = strchr(list, ',');
        if (list)
            list++;
    }
    return false;
}

static bool normalize_list(unsigned kind, char *list)
{
    char *out = list;
    for (char *p = list; p; ) {
        char *end = strchr(p, ',');
        if (end)
            *end++ = 0;
        if (kind == CIEL_EXTENSION && *p == '.')
            p++;
        if (!association_key(kind, p) || (out != list && association_contains(list, p)))
            return false;
        if (out != list)
            *out++ = ',';
        size_t n = strlen(p);
        memmove(out, p, n + 1);
        out += n;
        p = end;
    }
    return true;
}

static bool version(const char *s, unsigned parts[3])
{
    for (unsigned i = 0; i < 3; i++) {
        if (*s < '0' || *s > '9')
            return false;
        do {
            unsigned digit = *s++ - '0';
            if (parts[i] > (UINT32_MAX - digit) / 10)
                return false;
            parts[i] = parts[i] * 10 + digit;
        } while (*s >= '0' && *s <= '9');
        if (!*s)
            return true;
        if (*s++ != '.')
            return false;
    }
    return false;
}

static int member(fs_node_t *dir, const char *base, const char *path, bool elf)
{
    fs_node_t *file;
    size_t n = strlen(path);
    if (!fs_relative_path(path) || strlen(base) + 1 + n >= FS_PATH_MAX ||
        (elf && (n <= 4 || strcmp(path + n - 4, ".elf"))))
        return 0;
    fs_result_t result = fs_resolve(dir, path, &file);
    if (result == FS_ERR_NOMEM)
        return -1;
    return result == FS_OK && file->type == FS_FILE &&
           file->size && (!elf || file->readonly || elf_executable(file));
}

/* 1 accepted, 0 invalid, -1 allocation failure (keep the old index). */
static int parse(app_entry_t *app, fs_node_t *dir, const char *base)
{
    fs_node_t *m;
    fs_result_t result = fs_resolve(dir, "manifest", &m);
    if (result == FS_ERR_NOMEM)
        return -1;
    if (result || m->type != FS_FILE || !m->size || m->size > 4096)
        return 0;
    size_t len = strlen(base) + strlen(dir->name) + 2;
    char *text = app->storage = kmalloc(m->size + 1 + len);
    if (!text)
        return -1;
    if (!fs_read_at(m, 0, text, m->size))
        return -1;
    text[m->size] = 0;
    char *bundle = text + m->size + 1;
    ksnprintf(bundle, len, "%s/%s", base, dir->name);
    app->bundle = bundle;
    app->revision = m->revision;
    for (size_t i = 0; i < m->size; i++)
        if ((unsigned char)text[i] < 32 && text[i] != '\n' &&
            !(text[i] == '\r' && text[i + 1] == '\n'))
            return 0;

    enum { APP = 1, DESKTOP = 2, COMMANDS = 4, FILES = 8, REQUIRES = 16, PERMISSIONS = 32 };
    unsigned seen = 0, section = 0;
    const char *icon = NULL, *shortcut = NULL;
    const char *single = NULL, *system = NULL, *arch = NULL, *disk = NULL;
    while (*text) {
        char *line = text;
        while (*text && *text != '\n')
            text++;
        if (*text)
            *text++ = 0;
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r')
            line[n - 1] = 0;
        if (!*line || *line == '#' || *line == ';')
            continue;
        if (*line == '[') {
            section = !strcmp(line, "[app]") ? APP :
                      !strcmp(line, "[desktop]") ? DESKTOP :
                      !strcmp(line, "[files]") ? FILES :
                      !strcmp(line, "[requires]") ? REQUIRES :
                      !strcmp(line, "[permissions]") ? PERMISSIONS :
                      !strcmp(line, "[commands]") ? COMMANDS : 0;
            if (!section || (seen & section))
                return 0;
            seen |= section;
            continue;
        }
        char *v = strchr(line, '=');
        if (!v || !v[1])
            return 0;
        *v++ = 0;
        if (section == COMMANDS) {
            int valid = token(line, false) ? member(dir, bundle, v, true) : 0;
            if (valid != 1)
                return valid;
            for (app_command_t *c = app->commands; c; c = c->next)
                if (!strcmp(c->name, line))
                    return 0;
            app_command_t *c = kmalloc(sizeof(*c));
            if (!c)
                return -1;
            *c = (app_command_t){ line, v, app->commands };
            app->commands = c;
            continue;
        }
        const char **slot = NULL;
        if (section == APP) {
            if (!strcmp(line, "id")) slot = &app->id;
            if (!strcmp(line, "name")) slot = &app->name;
            if (!strcmp(line, "version")) slot = &app->version;
            if (!strcmp(line, "summary")) slot = &app->summary;
        } else if (section == DESKTOP) {
            if (!strcmp(line, "exec")) slot = &app->exec;
            if (!strcmp(line, "icon")) slot = &icon;
            if (!strcmp(line, "category")) slot = &app->category;
            if (!strcmp(line, "shortcut")) slot = &shortcut;
            if (!strcmp(line, "single_instance")) slot = &single;
            if (!strcmp(line, "roles")) slot = &app->roles;
        } else if (section == FILES) {
            if (!strcmp(line, "mime")) slot = &app->mime;
            if (!strcmp(line, "extensions")) slot = &app->extensions;
        } else if (section == REQUIRES) {
            if (!strcmp(line, "system")) slot = &system;
            if (!strcmp(line, "architecture")) slot = &arch;
        } else if (section == PERMISSIONS) {
            if (!strcmp(line, "disk")) slot = &disk;
        }
        if (!slot || *slot)
            return 0;
        if ((slot == &app->roles && !normalize_list(CIEL_ROLE, v)) ||
            (slot == &app->extensions && !normalize_list(CIEL_EXTENSION, v)) ||
            (slot == &app->mime && !normalize_list(CIEL_MIME, v)))
            return 0;
        *slot = v;
    }
    if (!token(app->id, true) || !app->name || *app->name == ' ' ||
        strlen(app->name) >= FS_NAME_MAX || !token(app->version, false) ||
        strlen(app->version) >= sizeof(((ciel_app_info_t *)0)->version) ||
        (app->personal && !strncmp(app->id, "org.ciel.", 9)) ||
        ((seen & COMMANDS) && !app->commands) ||
        (!app->exec && !app->commands))
        return 0;
    if (((seen & FILES) && (!app->exec || (!app->extensions && !app->mime))) ||
        ((seen & REQUIRES) && !arch && !system) ||
        (single && strcmp(single, "true") && strcmp(single, "false") &&
         (strcmp(single, "argument") || (seen & FILES))))
        return 0;
    if (seen & DESKTOP) {
        int valid = app->exec ? member(dir, bundle, app->exec, true) : 0;
        if (valid != 1)
            return valid;
    }
    if ((seen & PERMISSIONS) && (!disk || strcmp(disk, "prompt")))
        return 0;
    app->disk_prompt = disk != NULL;
    app->instance_by_argument = single && !strcmp(single, "argument");
    app->single_instance = app->instance_by_argument || (single && !strcmp(single, "true"));
    if (system) {
        unsigned need[3] = {0}, have[3] = {0};
        if (!version(system, need) || !version(CIEL_VERSION, have))
            return 0;
        for (unsigned i = 0; i < 3; i++)
            if (need[i] != have[i]) {
                if (need[i] > have[i])
                    app->compatibility = CIEL_APP_VERSION;
                break;
            }
    }
    if (arch) {
        if (!token(arch, false))
            return 0;
        if (strcmp(arch, CIEL_TARGET))
            app->compatibility = CIEL_APP_ARCH;
    }
    if (shortcut && strcmp(shortcut, "1") && strcmp(shortcut, "0"))
        return 0;
    app->shortcut = shortcut && *shortcut == '1';
    if (!app->category)
        app->category = "Programs";
    app->icon_name = "app";
    if (icon && !strncmp(icon, "system:", 7)) {
        if (!token(icon + 7, false))
            return 0;
        app->icon_name = icon + 7;
    } else if (icon) {
        int valid = member(dir, bundle, icon, false);
        if (valid != 1)
            return valid;
        app->icon_resource = icon;
        app->icon_key = kmalloc(strlen(app->id) + 2);
        if (!app->icon_key)
            return -1;
        app->icon_key[0] = '@';
        strcpy(app->icon_key + 1, app->id);
        app->icon_name = app->icon_key;
    }
    return 1;
}

static int order(const app_entry_t *a, const app_entry_t *b)
{
    int cmp = strcmp(a->category, b->category);
    if (!cmp)
        cmp = strcmp(a->name, b->name);
    return cmp ? cmp : strcmp(a->id, b->id);
}

bool catalog_refresh(void)
{
    app_entry_t *next = NULL;
    size_t used = 0, capacity = 0;
    const char *roots[] = { "/apps", known_path(CIEL_PATH_USER_APPS) };
    for (unsigned r = 0; r < ARRAY_SIZE(roots); r++) {
        fs_node_t *root;
        fs_result_t result = fs_resolve(fs_root(), roots[r], &root);
        if (result == FS_ERR_NOMEM)
            goto fail;
        if (result != FS_OK)
            continue;
        fs_iter_t it = {0};
        for (fs_node_t *item; (item = fs_next(root, &it)); ) {
            fs_node_t *d = item;
            size_t n = strlen(d->name);
            if (d->type != FS_DIR || n <= 4 || strcmp(d->name + n - 4, ".app"))
                continue;
            d = fs_child(root, item->name);
            if (!d)
                goto fail;
            app_entry_t app = { .personal = r != 0 };
            int result = parse(&app, d, roots[r]);
            if (result <= 0) {
                dispose(&app);
                if (result < 0)
                    goto fail;
                continue;
            }
            size_t i = 0;
            while (i < used && strcmp(next[i].id, app.id))
                i++;
            if (i < used) {
                /* Never let a personal install displace a global identity.
                 * Within one scope exclude all copies, not just the last. */
                if (next[i].personal == app.personal)
                    next[i].conflict = true;
                dispose(&app);
                continue;
            }
            if (used == capacity) {
                capacity = capacity ? capacity * 2 : 4;
                app_entry_t *grown = krealloc(next, capacity * sizeof(*next));
                if (!grown) {
                    dispose(&app);
                    goto fail;
                }
                next = grown;
            }
            next[used++] = app;
        }
        if (it.error != FS_ERR_NOENT)
            goto fail;
    }
    for (size_t i = 0; i < count; i++)
        dispose(&entries[i]);
    kfree(entries);
    entries = next;
    count = 0;
    for (size_t i = 0; i < used; i++) {
        app_entry_t app = entries[i];
        if (app.conflict) {
            dispose(&app);
            continue;
        }
        size_t j = count++;
        while (j && order(&app, &entries[j - 1]) < 0) {
            entries[j] = entries[j - 1];
            j--;
        }
        entries[j] = app;
    }
    generation++;
    return true;
fail:
    while (used)
        dispose(&next[--used]);
    kfree(next);
    return false;
}

uint32_t catalog_generation(void)
{
    return generation;
}

const app_entry_t *catalog_entries(size_t *size)
{
    *size = count;
    return entries;
}

void catalog_seed_desktop(void)
{
    fs_node_t *desktop, *config, *marker;
    if (fs_resolve(fs_root(), known_path(CIEL_PATH_DESKTOP), &desktop) ||
        fs_resolve(fs_root(), known_path(CIEL_PATH_USER_CONFIG), &config) ||
        desktop->type != FS_DIR || config->type != FS_DIR ||
        fs_lookup(config, "desktop.seed", &marker) != FS_ERR_NOENT)
        return;
    for (size_t i = 0; i < count; i++) {
        const app_entry_t *app = &entries[i];
        if (!app->shortcut || !app->exec || app->personal || app->compatibility ||
            strncmp(app->id, "org.ciel.", 9) || strchr(app->name, '/') ||
            !strcmp(app->name, ".") || !strcmp(app->name, ".."))
            continue;
        fs_result_t r = fs_symlink(desktop, app->name, app->bundle);
        if (r && r != FS_ERR_EXIST)
            return;
    }
    /* Keep the marker outside Desktop so an empty Desktop stays empty. */
    fs_create(config, "desktop.seed", NULL);
}

static fs_node_t *installed(const app_entry_t *app)
{
    fs_node_t *dir;
    if (!app || fs_resolve(fs_root(), app->bundle, &dir) != FS_OK)
        return NULL;
    fs_node_t *m = fs_child(dir, "manifest");
    return m && m->revision == app->revision ? dir : NULL;
}

const app_entry_t *catalog_find(const char *id)
{
    for (size_t i = 0; id && i < count; i++)
        if (!strcmp(entries[i].id, id))
            return &entries[i];
    return NULL;
}

const app_entry_t *catalog_owner(const fs_node_t *node)
{
    const fs_node_t *global = fs_child(fs_root(), "apps");
    fs_node_t *personal = NULL;
    fs_resolve(fs_root(), known_path(CIEL_PATH_USER_APPS), &personal);
    while (node && node->parent && node->parent != global && node->parent != personal)
        node = node->parent;
    if (!node || !node->parent)
        return NULL;
    for (size_t i = 0; i < count; i++) {
        const char *name = strrchr(entries[i].bundle, '/') + 1;
        if (!strcmp(name, node->name) && installed(&entries[i]) == node)
            return &entries[i];
    }
    return NULL;
}

static fs_node_t *member_file(fs_node_t *dir, const char *path)
{
    fs_node_t *file;
    return dir && path && fs_resolve(dir, path, &file) == FS_OK &&
           file->type == FS_FILE ? file : NULL;
}

static fs_node_t *executable(fs_node_t *dir, const char *path)
{
    fs_node_t *file = member_file(dir, path);
    return elf_executable(file) ? file : NULL;
}

fs_node_t *catalog_desktop(const app_entry_t *app)
{
    return app && !app->compatibility ? executable(installed(app), app->exec) : NULL;
}

bool catalog_available(const app_entry_t *app)
{
    return app && !app->compatibility && app->exec && member_file(installed(app), app->exec);
}

const fs_node_t *catalog_icon(const char *id)
{
    const app_entry_t *app = catalog_find(id);
    return app ? member_file(installed(app), app->icon_resource) : NULL;
}

static fs_node_t *standalone(fs_node_t *dir, const char *name)
{
    fs_node_t *file = executable(dir, name);
    if (file)
        return file;
    char path[FS_PATH_MAX];
    size_t n = strlen(name);
    if (n + 4 >= sizeof(path) || (n >= 4 && !strcmp(name + n - 4, ".elf")))
        return NULL;
    ksnprintf(path, sizeof(path), "%s.elf", name);
    return executable(dir, path);
}

fs_node_t *command_resolve(fs_node_t *cwd, const char *name)
{
    int error;
    return command_lookup(cwd, name, &error);
}

fs_node_t *command_lookup(fs_node_t *cwd, const char *name, int *error)
{
    *error = CIEL_APP_INVALID;
    if (!name || !*name || strlen(name) >= FS_PATH_MAX)
        return NULL;
    if (!strcmp(name, "/system/bin/cat.elf") || !strcmp(name, "/system/bin/echo.elf"))
        return executable(fs_root(), "/system/bin/corebox.elf");
    if (strchr(name, '/')) {
        fs_node_t *file = standalone(cwd, name);
        const app_entry_t *owner = file ? catalog_owner(file) : NULL;
        if (owner && owner->compatibility) {
            *error = owner->compatibility;
            return NULL;
        }
        return file;
    }
    if (!token(name, false))
        return NULL;
    static const struct { const char *name, *image; } aliases[] = {
#define LOCAL(cmd, ...) { #cmd, "corebox.elf" },
#define NET(cmd, ...) { #cmd, "netutils.elf" },
#include "../../system/commands.def"
#undef LOCAL
#undef NET
    };
    const char *dirs[] = { "/system/bin", known_path(CIEL_PATH_USER_BIN) };
    for (size_t i = 0; i < ARRAY_SIZE(dirs); i++) {
        fs_node_t *dir;
        if (fs_resolve(fs_root(), dirs[i], &dir) != FS_OK)
            continue;
        if (!i)
            for (unsigned j = 0; j < ARRAY_SIZE(aliases); j++)
                if (!strcmp(aliases[j].name, name))
                    return executable(dir, aliases[j].image);
        fs_node_t *file = standalone(dir, name);
        if (file)
            return file;
    }
    const app_entry_t *best = NULL;
    const char *path = NULL;
    for (size_t i = 0; i < count; i++) {
        const app_entry_t *app = &entries[i];
        for (app_command_t *c = app->commands; c; c = c->next) {
            if (strcmp(c->name, name))
                continue;
            if (app->compatibility) {
                *error = app->compatibility;
                continue;
            }
            if (!best || app->personal > best->personal ||
                (app->personal == best->personal && strcmp(app->id, best->id) < 0)) {
                best = app;
                path = c->exec;
            }
        }
    }
    return executable(installed(best), path);
}
