#include <ciel/api.h>
#include <ciel/string.h>

const char *ciel_get_user(void)
{
    static ciel_user_t user;
    if (!user.username[0] && ciel_account(CIEL_CURRENT_USER, &user) != 1)
        return NULL;
    return user.username;
}

/* The session identity cannot change during the process lifetime. */
static const char *personal(unsigned kind, char path[64])
{
    if (!*path && ciel_path(kind, NULL, path, 64))
        return NULL;
    return path;
}

const char *ciel_get_home(void)
{
    static char path[64];
    return personal(CIEL_PATH_HOME, path);
}

const char *ciel_get_config_dir(void)
{
    static char path[64];
    return personal(CIEL_PATH_USER_CONFIG, path);
}

const char *ciel_get_data_dir(void)
{
    static char path[64];
    return personal(CIEL_PATH_USER_DATA, path);
}

const char *ciel_get_cache_dir(void)
{
    static char path[64];
    return personal(CIEL_PATH_USER_CACHE, path);
}

/* Join onto a canonical directory. Never return a usable truncated prefix. */
int ciel_path_join(const char *base, const char *path, char *out, unsigned capacity)
{
    if (!out || capacity < 2)
        return -1;
    out[0] = 0;
    if (!base || *base != '/' || !path)
        return -1;
    if (capacity > CIEL_PATH_MAX)
        capacity = CIEL_PATH_MAX;
    if (ciel_strlcpy(out, *path == '/' ? "/" : base, capacity) >= capacity) {
        out[0] = 0;
        return -1;
    }
    size_t used = strlen(out);
    while (*path) {
        if (*path == '/') {
            path++;
            continue;
        }
        const char *part = path;
        while (*path && *path != '/')
            path++;
        size_t n = path - part;
        if (n == 1 && *part == '.')
            continue;
        if (n == 2 && !memcmp(part, "..", 2)) {
            while (used > 1 && out[--used] != '/')
                ;
            continue;
        }
        if (n >= CIEL_NAME_MAX || used + (used > 1) + n >= capacity) {
            out[0] = 0;
            return -1;
        }
        if (used > 1)
            out[used++] = '/';
        memcpy(out + used, part, n);
        used += n;
    }
    out[used] = 0;
    return 0;
}
