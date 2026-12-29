#include "internal.h"
#include <errno.h>

pkg_repo_t *repositories;

static bool configure(pkg_repo_t *repo, const char *url, const char *key)
{
    const char *host;
    if (!strncmp(url, "http://", 7))
        host = url + 7;
    else if (!strncmp(url, "https://", 8))
        host = url + 8;
    else
        return false;
    size_t n = strlen(url);
    if (n >= sizeof(repo->url) || !isalnum(*host) || strcspn(host, "/") >= 128 ||
        strpbrk(url, "@?#\\") || strlen(key) != 64)
        return false;
    for (const char *p = host; *p; p++)
        if (!isgraph(*p))
            return false;
    const char *end = host + strcspn(host, "/");
    const char *p = host;
    while (p < end && (isalnum(*p) || *p == '.' || *p == '-'))
        p++;
    if (p != end) {
        if (*p++ != ':' || p == end || end - p > 5)
            return false;
        unsigned port = 0;
        while (p != end) {
            if (!isdigit(*p))
                return false;
            port = port * 10 + (*p++ - '0');
        }
        if (!port || port > 65535)
            return false;
    }
    for (unsigned i = 0; i < 64; i++) {
        if (!isxdigit(key[i]))
            return false;
        repo->key[i] = tolower(key[i]);
    }
    repo->key[64] = 0;
    while (url[n - 1] == '/')
        n--;
    memcpy(repo->url, url, n);
    repo->url[n] = 0;
    return true;
}

static int config_dir(bool global, char dir[PATH], bool create)
{
    if (ciel_path(global ? CIEL_PATH_CONFIG : CIEL_PATH_USER_CONFIG, "repos", dir, PATH))
        return fail("Cannot locate repository directory");
    struct stat st;
    if (!lstat(dir, &st))
        return S_ISDIR(st.st_mode) ? 0 : fail("Invalid repository directory");
    if (errno != ENOENT || (create && ciel_mkdir(dir)))
        return fail("Cannot access repository directory");
    return create ? 0 : 1;
}

static int config_path(const char *dir, const char *id, char path[PATH])
{
    char file[48];
    if (!valid_id(id))
        return fail("Invalid repository ID");
    snprintf(file, sizeof(file), "%s.conf", id);
    return ciel_path_join(dir, file, path, PATH);
}

static int legacy_path(bool global, char path[PATH])
{
    return global ? ciel_path(CIEL_PATH_CONFIG, "pkg.conf", path, PATH)
                  : ciel_path(CIEL_APP_CONFIG, "repo", path, PATH);
}

static bool label_ok(const char *s)
{
    if (strlen(s) >= sizeof(((pkg_repo_t *)0)->name))
        return false;
    for (; *s; s++)
        if ((unsigned char)*s < 32 || *s == 127)
            return false;
    return true;
}

/* Keep the one-line factory format compatible with creg and older profiles. */
static bool parse_config(pkg_repo_t *repo, char *text, bool legacy)
{
    if (legacy) {
        char *key = strchr(text, ' ');
        if (!key)
            return false;
        *key++ = 0;
        return configure(repo, text, key);
    }
    if (!strcmp(text, "enabled=false")) {
        repo->disabled = true;
        return true;
    }
    char *url = NULL, *key = NULL, *name = NULL;
    while (text) {
        char *line = text;
        text = strchr(line, '\n');
        if (text)
            *text++ = 0;
        line[strcspn(line, "\r")] = 0;
        if (!*line || *line == '#' || *line == ';')
            continue;
        char *v = strchr(line, '=');
        if (!v)
            return false;
        *v++ = 0;
        if (!strcmp(line, "url") && !url)
            url = v;
        else if (!strcmp(line, "key") && !key)
            key = v;
        else if (!strcmp(line, "name") && !name && label_ok(v))
            name = v;
        else
            return false;
    }
    if (name)
        strcpy(repo->name, name);
    return url && key && configure(repo, url, key);
}

static int read_config(const char *path, const char *id, const char *source, bool legacy)
{
    struct stat st;
    if (lstat(path, &st))
        return errno == ENOENT ? 1 : fail("Cannot read %s repository %s", source, id);
    char text[512];
    if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size >= (int)sizeof(text))
        return fail("Invalid %s repository file for %s", source, id);
    int fd = ciel_open(path);
    if (fd < 0)
        return fail("Cannot open %s repository %s", source, id);
    int n = ciel_read(fd, text, sizeof(text) - 1);
    ciel_close(fd);
    if (n != st.st_size || memchr(text, 0, n))
        return fail("Cannot read %s repository %s", source, id);
    while (n && (text[n - 1] == '\n' || text[n - 1] == '\r'))
        n--;
    text[n] = 0;

    /* The built-in ID sorts first. Each higher scope replaces only its own ID. */
    pkg_repo_t **slot = &repositories;
    if (strcmp(id, "ciel"))
        while (*slot && (!strcmp((*slot)->id, "ciel") || strcmp((*slot)->id, id) < 0))
            slot = &(*slot)->next;
    pkg_repo_t *r = calloc(1, sizeof(*r));
    if (!r)
        return fail("Out of memory reading repositories");
    if (!parse_config(r, text, legacy)) {
        free(r);
        return fail("Invalid %s repository %s", source, id);
    }
    strcpy(r->id, id);
    r->source = source;
    pkg_repo_t *prev = *slot;
    if (prev && !strcmp(prev->id, id)) {
        r->next = prev->next;
        free(prev);
    } else
        r->next = prev;
    *slot = r;
    return 0;
}

static int read_scope(bool global)
{
    char dir[PATH], path[PATH];
    const char *scope = global ? "global" : "personal";
    if (legacy_path(global, path) || read_config(path, "ciel", scope, true) < 0)
        return -1;
    int rc = config_dir(global, dir, false);
    if (rc)
        return rc < 0 ? -1 : 0;
    int fd = ciel_opendir(dir);
    if (fd < 0)
        return fail("Cannot read %s repositories", scope);
    ciel_dirent_t e;
    while ((rc = ciel_readdir(fd, &e)) == 1) {
        size_t n = strlen(e.name);
        if (n <= 5 || strcmp(e.name + n - 5, ".conf"))
            continue;
        e.name[n - 5] = 0;
        if (config_path(dir, e.name, path) || read_config(path, e.name, scope, false)) {
            ciel_close(fd);
            return -1;
        }
    }
    ciel_close(fd);
    return rc ? fail("Cannot enumerate repositories") : 0;
}

int pkg_repos(bool global)
{
    clear_catalog();
    if (read_config("/system/registry/pkg.conf", "ciel", "system", true))
        return fail("Missing or invalid system repository");
    if (read_scope(true) || (!global && read_scope(false)))
        return -1;
    return 0;
}

static pkg_repo_t *lookup(const char *id)
{
    for (pkg_repo_t *r = repositories; r; r = r->next)
        if (!strcmp(r->id, id))
            return r;
    return NULL;
}

static int writable(bool global)
{
    ciel_user_t user;
    if (global && (ciel_account(CIEL_CURRENT_USER, &user) != 1 || user.gid != CIEL_GROUP_ADMINS))
        return fail("Only admins can change the global repositories");
    return 0;
}

static int save_config(bool global, const char *id, const char *text)
{
    char dir[PATH], path[PATH];
    if (config_dir(global, dir, true) || config_path(dir, id, path))
        return -1;
    struct stat st;
    bool exists = !lstat(path, &st);
    if ((!exists && errno != ENOENT) || (exists && !S_ISREG(st.st_mode)))
        return fail("Invalid repository file");
    int old = exists ? ciel_open(path) : -1;
    if (exists && old < 0)
        return fail("Cannot open repository settings");
    int rc = ciel_replace_file(path, old, text, strlen(text));
    if (old >= 0)
        ciel_close(old);
    return rc || ciel_sync() ? fail("Cannot save repository") : 0;
}

int pkg_set_repo(bool global, const char *id, const char *url, const char *key, const char *name,
                 bool create)
{
    if (writable(global))
        return -1;
    char generated[41];
    if (!id) {
        uint8_t digest[32];
        size_t n = strlen(url);
        while (n && url[n - 1] == '/')
            n--;
        if (ciel_sha256(url, n, digest))
            return fail("Cannot derive repository ID");
        strcpy(generated, "repo-");
        encode(generated + 5, digest, 6);
        id = generated;
    }
    if (!valid_id(id) || !label_ok(name))
        return fail("Invalid repository ID or name");
    if (create || !key) {
        if (pkg_repos(global))
            return -1;
        pkg_repo_t *current = lookup(id);
        if (create && current)
            return fail("Repository %s already exists", id);
        if (!key) {
            if (!current || current->disabled)
                return fail("A signing key is required for %s", id);
            key = current->key;
        }
    }
    pkg_repo_t next;
    if (!configure(&next, url, key))
        return fail("Expected HTTP(S) URL and Ed25519 key (64 hex digits)");
    char text[512];
    snprintf(text, sizeof(text), "url=%s\nkey=%s\nname=%s\n", next.url, next.key, name);
    return save_config(global, id, text);
}

/* Removing an inherited entry hides it in this scope. Reset restores inheritance. */
int pkg_remove_repo(bool global, const char *id, bool reset)
{
    if (writable(global))
        return -1;
    if (!valid_id(id))
        return fail("Invalid repository ID");
    if (!reset) {
        if (pkg_repos(global))
            return -1;
        pkg_repo_t *current = lookup(id);
        if (!current || current->disabled)
            return fail("Unknown repository %s", id);
        if (strcmp(current->source, global ? "global" : "personal"))
            return save_config(global, id, "enabled=false\n");
    }
    char dir[PATH], path[PATH];
    int rc = config_dir(global, dir, false);
    if (rc < 0)
        return -1;
    if (!rc && (config_path(dir, id, path) || (unlink(path) && errno != ENOENT)))
        return fail("Cannot remove repository %s", id);
    if (!strcmp(id, "ciel") && (legacy_path(global, path) || (unlink(path) && errno != ENOENT)))
        return fail("Cannot reset legacy repository");
    return ciel_sync() ? fail("Cannot sync repositories") : 0;
}
