#include <ciel/api.h>
#include <ctype.h>
#include <stdlib.h>
#include "bridge.h"

/* A bounded per-profile hive, never a path derived from a key. Key records
 * have no name bytes; the default value has a one-byte (empty) name. */
enum { MAX_HIVE = 16384, MAX_KEY = 256, MAX_DATA = 4096 };
typedef struct { uint16_t key, name, bytes, type; } record_t;
typedef struct key { struct key *next; char path[MAX_KEY]; } key_t;
static key_t *keys;

enum { LOOKUP, CREATE, WRITE, ERASE };

static int change(const char *path, const char *name, int action,
                  unsigned *type, void *data, unsigned *bytes)
{
    char file[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CONFIG, "winrun.hive", file, sizeof(file)))
        return 5;
    unsigned k = strlen(path) + 1, n = name ? strlen(name) + 1 : 0;
    if (n > MAX_KEY || (action == WRITE && (*bytes > MAX_DATA || *type > 65535 || (*bytes && !data))))
        return 87;
    int fd = ciel_open(file);
    if (fd < 0 && fd != CIEL_ERR_NOT_FOUND)
        return 5;
    int result = 13;
    unsigned char *buf = malloc(MAX_HIVE);
    if (!buf) { result = 8; goto done; }
    uint64_t length = 0;
    if (fd >= 0 && (ciel_file_size(fd, &length) || length > MAX_HIVE ||
                    ciel_read(fd, buf, length) != (int)length))
        goto done;
    unsigned size = length, at = 0;
    while (at < size) {
        record_t r;
        if (size-at < sizeof(r)) goto done;
        memcpy(&r, buf+at, sizeof(r));
        unsigned total = sizeof(r) + r.key + r.name + r.bytes;
        if (!r.key || r.key > MAX_KEY || r.name > MAX_KEY || r.bytes > MAX_DATA || total > size-at)
            goto done;
        unsigned char *p = buf+at+sizeof(r);
        if (r.key == k && r.name == n && !memcmp(p, path, k) && (!n || !memcmp(p+k, name, n))) {
            if (action == LOOKUP || action == CREATE) {
                if (type) *type = r.type;
                result = action == CREATE ? 183 : 0;
                if (bytes) {
                    if (data && *bytes < r.bytes) result = 234;
                    else if (data) memcpy(data, p+k+n, r.bytes);
                    *bytes = r.bytes;
                }
                goto done;
            }
            memmove(buf+at, buf+at+total, size-at-total);
            size -= total;
            goto save;
        }
        at += total;
    }
    if (action == LOOKUP || action == ERASE) { result = 2; goto done; }
save:
    if (action != ERASE) {
        record_t r = {k, n, bytes ? *bytes : 0, type ? *type : 0};
        if (sizeof(r)+k+n+r.bytes > MAX_HIVE-size) { result = 112; goto done; }
        memcpy(buf+size, &r, sizeof(r)); size += sizeof(r);
        memcpy(buf+size, path, k); size += k;
        if (n) { memcpy(buf+size, name, n); size += n; }
        if (r.bytes) { memcpy(buf+size, data, r.bytes); size += r.bytes; }
    }
    result = ciel_replace_file(file, fd < 0 ? -1 : fd, buf, size) ? 5 : 0;
done:
    free(buf);
    if (fd >= 0) ciel_close(fd);
    return result;
}

static const char *key_path(key_t *handle)
{
    if ((uintptr_t)handle == 0x80000001) return "hkcu";
    for (key_t *k = keys; k; k = k->next)
        if (k == handle) return k->path;
    return NULL;
}

static int open_key(key_t *parent, const char *name, key_t **out, int create, unsigned *disposition)
{
    const char *base = key_path(parent);
    if (!base || !out || !name || !*name || strlen(base)+strlen(name)+2 > MAX_KEY)
        return 87;
    key_t *k = malloc(sizeof(*k));
    if (!k) return 8;
    strcpy(k->path, base);
    strcat(k->path, "\\");
    strcat(k->path, name);
    for (char *p = k->path; *p; p++)
        *p = tolower((unsigned char)*p);
    int result = change(k->path, NULL, create ? CREATE : LOOKUP, NULL, NULL, NULL);
    if (result && result != 183) { free(k); return result; }
    if (disposition) *disposition = result ? 2 : 1;
    k->next = keys;
    *out = keys = k;
    return 0;
}

static int WINAPI RegCreateKeyExA(key_t *root, const char *path, unsigned reserved, char *cls,
    unsigned options, unsigned access, void *security, key_t **out, unsigned *disposition)
{
    (void)cls; (void)access; (void)security;
    if (reserved || options) return 87;
    return open_key(root, path, out, 1, disposition);
}
static int WINAPI RegCreateKeyA(key_t *root, const char *path, key_t **out)
{
    return open_key(root, path, out, 1, NULL);
}
static int WINAPI RegOpenKeyExA(key_t *root, const char *path, unsigned options, unsigned access, key_t **out)
{
    (void)access;
    return options ? 87 : open_key(root, path, out, 0, NULL);
}
static int WINAPI RegOpenKeyA(key_t *root, const char *path, key_t **out)
{
    return open_key(root, path, out, 0, NULL);
}
static int WINAPI RegCloseKey(key_t *key)
{
    if ((uintptr_t)key == 0x80000001) return 0;
    for (key_t **link = &keys; *link; link = &(*link)->next)
        if (*link == key) {
            *link = key->next;
            free(key);
            return 0;
        }
    return 6;
}

static int value(key_t *key, const char *name, int action, unsigned *type, void *data, unsigned *size)
{
    const char *path = key_path(key);
    if (!path) return 6;
    char lower[MAX_KEY] = "";
    if (name && strlcpy(lower, name, sizeof(lower)) >= sizeof(lower)) return 87;
    for (char *p = lower; *p; p++) *p = tolower((unsigned char)*p);
    return change(path, lower, action, type, data, size);
}

static int WINAPI RegQueryValueExA(key_t *key, const char *name, void *reserved,
                                    unsigned *type, void *data, unsigned *size)
{
    if (reserved || (data && !size)) return 87;
    return value(key, name, LOOKUP, type, data, size);
}
static int WINAPI RegSetValueExA(key_t *key, const char *name, unsigned reserved,
                                  unsigned type, void *data, unsigned size)
{
    return reserved ? 87 : value(key, name, WRITE, &type, data, &size);
}
static int WINAPI RegDeleteValueA(key_t *key, const char *name)
{
    return value(key, name, ERASE, NULL, NULL, NULL);
}

void *ciel_win_resolve(const char *symbol, uint16_t ordinal)
{
    (void)ordinal;
    if (!symbol) return NULL;
    EXPORT(RegCreateKeyExA); EXPORT(RegCreateKeyA); EXPORT(RegOpenKeyExA); EXPORT(RegOpenKeyA);
    EXPORT(RegCloseKey); EXPORT(RegQueryValueExA); EXPORT(RegSetValueExA); EXPORT(RegDeleteValueA);
    return NULL;
}
