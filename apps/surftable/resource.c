#include "browser.h"
#include <ciel/http.h>
#include <ciel/string.h>
#include <ciel/version.h>
#include <stdlib.h>

static bool prefix(const char *s, const char *key)
{
    while (*key) {
        char c = *s++;
        if ((c >= 'A' && c <= 'Z' ? c + 32 : c) != *key++)
            return false;
    }
    return true;
}

static unsigned scheme(const char *s)
{
    return prefix(s, "https://") ? 8 : prefix(s, "http://") ? 7 : 0;
}

static size_t origin(const char *url)
{
    unsigned n = scheme(url);
    return n ? n + strcspn(url + n, "/?#") : 0;
}

static bool join(char *out, const char *base, unsigned n, const char *tail)
{
    if (n >= URL_SIZE || strlen(tail) >= URL_SIZE - n)
        return false;
    memcpy(out, base, n);
    strcpy(out + n, tail);
    return true;
}

/* A link is always resolved against the last response, not the editable
 * address field. A network document can never select the local loader. */
bool resolve(const char *base, const char *ref, char out[URL_SIZE])
{
    if (!*ref || strlen(ref) >= URL_SIZE)
        return false;
    for (const char *s = ref; *s; s++)
        if ((unsigned char)*s < 32 || *s == '\\')
            return false;
    if (scheme(ref))
        return join(out, "", 0, ref);
    if (!base) {
        if (prefix(ref, "file:///"))
            ref += 7;
        const char *ext = strrchr(ref, '.'), *slash = strchr(ref, '/');
        bool file = ext && prefix(ext, ".htm") && (!slash || strcspn(ref, ".:") > (size_t)(slash - ref));
        if (file || *ref == '/' || *ref == '.' || *ref == '~' ||
            !strcmp(ref, "about:home") || !strcmp(ref, "about:help"))
            return join(out, "", 0, ref);
        return !strstr(ref, "://") && join(out, "https://", 8, ref);
    }
    if (*ref == '#')
        return join(out, base, strcspn(base, "#"), ref);
    if (prefix(base, "about:") && (!strcmp(ref, "about:home") || !strcmp(ref, "about:help")))
        return join(out, "", 0, ref);
    if (ref[strcspn(ref, "/?#:")] == ':')
        return false;
    unsigned host = origin(base);
    if (!host && *base != '/')
        return false;
    if (host && !strncmp(ref, "//", 2))
        return join(out, base, scheme(base) - 2, ref);
    if (*ref == '?')
        return join(out, base, strcspn(base, "?#"), ref);
    unsigned dir = strcspn(base, "?#");
    while (dir > host && base[dir - 1] != '/')
        dir--;
    char path[URL_SIZE];
    if (!join(path, base + host, *ref == '/' ? 0 : dir - host, ref))
        return false;
    unsigned n = host;
    memcpy(out, base, n);
    const char *p = path;
    while (*p && *p != '#' && *p != '?') {
        if (*p == '/')
            p++;
        unsigned len = strcspn(p, "/?#");
        if (len == 2 && !memcmp(p, "..", 2)) {
            while (n > host && out[--n] != '/')
                ;
        } else if (!(len == 1 && *p == '.')) {
            if (n + len + 1 >= URL_SIZE)
                return false;
            out[n++] = '/';
            memcpy(out + n, p, len);
            n += len;
        }
        p += len;
    }
    if (n == host)
        out[n++] = '/';
    return ciel_strlcpy(out + n, p, URL_SIZE - n) < URL_SIZE - n;
}

static int receive(void *context, const void *data, unsigned bytes)
{
    resource_t *r = context;
    if (bytes > r->limit - r->size) {
        r->error = "Document exceeds the size limit";
        return -1;
    }
    unsigned need = r->size + bytes + 1;
    if (need > r->capacity) {
        unsigned cap = (need + 4095) & ~4095u;
        char *next = realloc(r->data, cap);
        if (!next) {
            r->error = "Not enough memory";
            return -1;
        }
        r->data = next;
        r->capacity = cap;
    }
    if (bytes)
        memcpy(r->data + r->size, data, bytes);
    r->size += bytes;
    r->data[r->size] = 0;
    return 0;
}

static void request(void *context, bool secure, const char *host, const char *path)
{
    resource_t *r = context;
    r->plain = false;
    size_t used = (secure ? 8 : 7) + strlen(host);
    if (!join(r->url, secure ? "https://" : "http://", secure ? 8 : 7, host) ||
        ciel_strlcpy(r->url + used, path, sizeof(r->url) - used) >= sizeof(r->url) - used)
        r->error = "Address too long";
}

static int header(void *context, const char *line)
{
    resource_t *r = context;
    if (prefix(line, "content-type:")) {
        line += 13;
        while (*line == ' ' || *line == '\t')
            line++;
        r->plain = prefix(line, "text/plain");
    }
    return 0;
}

bool resource_load(resource_t *r, const char *url, unsigned limit, bool document)
{
    *r = (resource_t){.limit = limit};
    if (scheme(url)) {
        ciel_http_options_t opt = {
            .url = url, .agent = "Surftable/" CIEL_VERSION " (Ciel)", .redirects = 5, .follow = document,
            .context = r, .request = request, .header = header, .body = receive
        };
        const char *error = NULL;
        int code = ciel_http_download(&opt, limit, &error);
        if (code < 0 && !r->error)
            r->error = error ? error : "Request failed";
        if (code >= 300 && (!document || !r->size))
            r->error = "HTTP request failed";
    } else {
        char path[URL_SIZE];
        if (!strcmp(url, "about:home") || !strcmp(url, "about:help")) {
            strcpy(r->url, url);
            if (ciel_path(CIEL_APP_BUNDLE, !strcmp(url, "about:home") ? "assets/home.html" : "assets/help.html",
                          path, sizeof(path)))
                r->error = "Missing start page";
        } else if (ciel_path(CIEL_PATH_CWD, url, path, sizeof(path)))
            r->error = "Invalid local path";
        else {
            strcpy(r->url, path);
            const char *ext = strrchr(path, '.');
            r->plain = ext && !strcmp(ext, ".txt");
        }
        int fd = r->error ? -1 : ciel_open(path);
        if (fd < 0 && !r->error)
            r->error = ciel_strerror(fd);
        if (fd >= 0) {
            char block[2048];
            int n;
            while ((n = ciel_read(fd, block, sizeof(block))) > 0)
                if (receive(r, block, n))
                    break;
            if (n < 0)
                r->error = ciel_strerror(n);
            ciel_close(fd);
        }
    }
    if (!r->error && !receive(r, NULL, 0))
        return true;
    free(r->data);
    r->data = NULL;
    return false;
}

bool subresource(resource_t *r, const char *base, const char *ref, unsigned limit)
{
    char url[URL_SIZE];
    if (!resolve(base, ref, url))
        return false;
    unsigned n = origin(base);
    if (origin(url) != n || memcmp(base, url, n) || (!n && *url != '/'))
        return false;
    url[strcspn(url, n ? "#" : "?#")] = 0;
    return resource_load(r, url, limit, false);
}
