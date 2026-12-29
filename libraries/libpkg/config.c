#include "internal.h"
#include <errno.h>

/* The machine override is under /config, which the VFS protects for non-admins.
 * An app preference remains private to the current home. */
static int repo_path(bool global, char path[PATH])
{
    return global ? ciel_path(CIEL_PATH_CONFIG, "pkg.conf", path, PATH)
                  : ciel_path(CIEL_APP_CONFIG, "repo", path, PATH);
}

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

int pkg_repo(bool global, pkg_repo_t *repo)
{
    static const char *sources[] = {"personal", "global", "system"};
    for (int i = global ? 1 : 0; i < 3; i++) {
        char path[PATH], line[340];
        if (i == 2)
            strcpy(path, "/system/registry/pkg.conf");
        else if (repo_path(i == 1, path))
            return fail("Cannot locate %s repository", sources[i]);
        struct stat st;
        if (lstat(path, &st)) {
            if (errno == ENOENT && i < 2)
                continue;
            return fail("Cannot read %s repository", sources[i]);
        }
        /* Fail closed on a malformed override instead of switching sources. */
        if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size >= (int)sizeof(line))
            return fail("Invalid %s repository file", sources[i]);
        int fd = ciel_open(path);
        if (fd < 0)
            return fail("Cannot open %s repository", sources[i]);
        int n = ciel_read(fd, line, sizeof(line) - 1);
        ciel_close(fd);
        if (n != st.st_size || memchr(line, 0, n))
            return fail("Cannot read %s repository", sources[i]);
        line[n] = 0;
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = 0;
        char *key = strchr(line, ' ');
        if (key)
            *key++ = 0;
        if (!key || !configure(repo, line, key))
            return fail("Invalid %s repository configuration", sources[i]);
        repo->source = sources[i];
        return 0;
    }
    return fail("Missing repository configuration");
}

int pkg_set_repo(bool global, const char *url, const char *key)
{
    ciel_user_t user;
    if (global && (ciel_account(CIEL_CURRENT_USER, &user) != 1 || user.gid != CIEL_GROUP_ADMINS))
        return fail("Only admins can change the global repository");
    char path[PATH];
    if (repo_path(global, path))
        return fail("Cannot locate repository configuration");
    struct stat st;
    bool exists = !lstat(path, &st);
    if ((!exists && errno != ENOENT) || (exists && !S_ISREG(st.st_mode)))
        return fail("Invalid repository file");
    if (!url) {
        if (exists && (unlink(path) || ciel_sync()))
            return fail("Cannot reset repository");
        return 0;
    }

    pkg_repo_t current, next;
    if (!key) {
        if (pkg_repo(global, &current))
            return -1;
        key = current.key;
    }
    if (!configure(&next, url, key))
        return fail("Expected HTTP(S) URL and optional Ed25519 key (64 hex digits)");
    char line[340];
    int n = snprintf(line, sizeof(line), "%s %s\n", next.url, next.key);
    int old = exists ? ciel_open(path) : -1;
    if (exists && old < 0)
        return fail("Cannot open repository settings");
    int rc = ciel_replace_file(path, old, line, n);
    if (old >= 0)
        ciel_close(old);
    return rc || ciel_sync() ? fail("Cannot save repository") : 0;
}
