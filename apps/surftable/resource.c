#include "browser.h"
#include <ciel/string.h>
#include <sys/mman.h>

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
        if (strstr(ref, "://"))
            return false;
        const char *port = strchr(ref, ':');
        if (port && port < ref + strcspn(ref, "/?#")) {
            size_t n = strspn(++port, "0123456789");
            if (!n || (port[n] && !strchr("/?#", port[n])))
                return false;
            if (n != 3 || strncmp(port, "443", 3))
                return join(out, "http://", 7, ref);
        }
        return join(out, "https://", 8, ref);
    }
    if (*ref == '#')
        return join(out, base, strcspn(base, "#"), ref);
    if (prefix(base, "about:") && (!strcmp(ref, "about:home") || !strcmp(ref, "about:help") ||
                                  !strncmp(ref, "about:help#", 11)))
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

bool subresource(const char *base, const char *ref, char url[URL_SIZE])
{
    if (!strcmp(base, "about:home") || !strcmp(base, "about:help")) {
        const char *asset = !strcmp(ref, "portal.css") ? "assets/portal.css" :
                            !strcmp(ref, "surftable.png") ? "assets/surftable.png" :
                            !strcmp(ref, "badge.png") ? "assets/badge.png" : NULL;
        return asset && !ciel_path(CIEL_APP_BUNDLE, asset, url, URL_SIZE);
    }
    if (!resolve(base, ref, url))
        return false;
    unsigned n = origin(base);
    if (origin(url) != n || memcmp(base, url, n) || (!n && *url != '/'))
        return false;
    url[strcspn(url, n ? "#" : "?#")] = 0;
    return true;
}

void release(resource_t *r)
{
    /* Release cache aliases before the last stage descriptor. The file
     * system discards the temporary node only once all references are gone. */
    if (r->data)
        munmap(r->data, r->size + !r->bundled);
    if (r->fd >= 3)
        ciel_close(r->fd);
    if (r->partial_path[0]) {
        ciel_unlink(r->partial_path);
        r->partial_path[0] = 0;
    }
    r->fd = -1;
    r->data = NULL;
}

void load_cancel(transfer_t *transfer)
{
    if (transfer->pid > 0) {
        if (transfer->job)
            transfer->job->dl_decision = DL_DECISION_CANCEL;
        ciel_kill(transfer->pid);
        ciel_wait(transfer->pid, NULL);
    }
    transfer->pid = 0;
    if (transfer->job) {
        if (transfer->job->partial_path[0]) {
            ciel_unlink(transfer->job->partial_path);
            transfer->job->partial_path[0] = 0;
        }
        ciel_shared_unmap(transfer->job);
    }
    transfer->job = NULL;
    if (transfer->stage >= 3)
        ciel_close(transfer->stage);
    transfer->stage = -1;
}

static int scratch(void)
{
    static unsigned sequence;
    char name[48] = ".page-", path[CIEL_PATH_MAX];
    ciel_u32(name + 6, ciel_getpid());
    strcat(name, "-");
    size_t at = strlen(name);
    for (unsigned attempt = 0; attempt < 32; attempt++) {
        ciel_u32(name + at, ++sequence);
        if (ciel_path(CIEL_APP_CACHE, name, path, sizeof(path)))
            return -1;
        int fd = ciel_open_flags(path, CIEL_O_RDWR | CIEL_O_STAGED);
        if (fd != CIEL_ERR_EXISTS)
            return fd;
    }
    return -1;
}

bool load_start(transfer_t *transfer, const char *url, const char *post, unsigned limit, unsigned mode)
{
    load_cancel(transfer);
    int fd = ciel_shared_create(sizeof(fetch_t)), local = -1;
    char path[CIEL_PATH_MAX];
    const char *why = "Cannot allocate loader";
    fetch_t *job = fd < 0 ? NULL : ciel_shared_map(fd, CIEL_MAP_READ | CIEL_MAP_WRITE);
    if (!job)
        goto fail;
    transfer->job = job;
    job->mode = mode;
    job->limit = limit;
    job->pre_cap = (mode == LOAD_FILE || mode == LOAD_PAGE) ? DL_PRE_CAP : 0;
    job->post = post != NULL;
    if (post)
        ciel_strlcpy(job->form, post, sizeof(job->form));
    ciel_strlcpy(job->url, url, sizeof(job->url));
    if (mode == LOAD_FILE)
        job->url[strcspn(job->url, "#")] = 0;
    if (!scheme(url)) {
        why = "Invalid local path";
        if (post)
            goto fail;
        job->local = true;
        if (!strcmp(url, "about:home") || !strcmp(url, "about:help")) {
            const char *asset = !strcmp(url, "about:home") ? "assets/home.html" : "assets/help.html";
            if (ciel_path(CIEL_APP_BUNDLE, asset, path, sizeof(path)))
                goto fail;
        } else {
            if (ciel_path(CIEL_PATH_CWD, job->url, path, sizeof(path)))
                goto fail;
            strcpy(job->url, path);
            const char *ext = strrchr(path, '.');
            job->plain = ext && !strcmp(ext, ".txt");
        }
        local = ciel_open(path);
        if (local < 0) {
            why = ciel_strerror(local);
            goto fail;
        }
    }
    why = "Cannot create temporary page";
    transfer->stage = scratch();
    if (transfer->stage < 0)
        goto fail;
    why = "Cannot start loader";
    if (ciel_path(CIEL_APP_BUNDLE, "fetch.elf", path, sizeof(path)))
        goto fail;
    ciel_spawn_io_t io = {{fd, transfer->stage, local}, -1};
    const char *args[] = {path};
    transfer->pid = ciel_spawn_io(path, 1, args, &io);
fail:
    if (fd >= 0)
        ciel_close(fd);
    if (local >= 0)
        ciel_close(local);
    if (transfer->pid > 0)
        return true;
    ciel_strlcpy(transfer->error, why, sizeof(transfer->error));
    load_cancel(transfer);
    return false;
}

int load_poll(transfer_t *transfer, resource_t *out)
{
    int status, stage = transfer->stage;
    fetch_t *job = transfer->job;
    int pid = ciel_wait_poll(transfer->pid, &status);
    if (!pid)
        return 0;
    transfer->pid = 0;
    uint64_t bytes = 0;
    bool file = job->mode == LOAD_FILE || job->mode == LOAD_MEDIA;
    bool has_partial = job->mode == LOAD_FILE && job->partial_path[0] != '\0';
    bool ok;
    if (has_partial) {
        ciel_dirent_t st;
        ok = pid > 0 && !status && ciel_stat(job->partial_path, &st) == 1 && st.size == job->size;
    } else {
        ok = pid > 0 && !status && !ciel_file_size(stage, &bytes) && bytes == job->size + !file;
    }
    if (ok && has_partial) {
        *out = (resource_t){.fd = -1, .size = job->size};
        strcpy(out->url, job->effective);
        suggest_name(out->url, job->filename, out->name);
        ciel_strlcpy(out->partial_path, job->partial_path, sizeof(out->partial_path));
        job->partial_path[0] = 0; /* ownership transferred to resource_t */
    } else if (ok && file) {
        *out = (resource_t){.fd = stage, .size = job->size};
        transfer->stage = -1;
        strcpy(out->url, job->effective);
        suggest_name(out->url, job->filename, out->name);
    } else if (ok) {
        char *data = mmap(NULL, bytes, PROT_READ, MAP_PRIVATE, stage, 0);
        if (data != MAP_FAILED && !data[job->size]) {
            *out = (resource_t){.data = data, .fd = stage, .size = job->size,
                                .plain = job->plain, .latin = job->latin};
            transfer->stage = -1;
            strcpy(out->url, job->effective);
        } else {
            if (data != MAP_FAILED)
                munmap(data, bytes);
            ok = false;
        }
    }
    if (!ok)
        ciel_strlcpy(transfer->error, *job->error ? job->error : "Cannot load page", sizeof(transfer->error));
    load_cancel(transfer);
    return ok ? 1 : -1;
}

void suggest_name(const char *url, const char *provided, char name[CIEL_NAME_MAX])
{
    fetch_suggest_name(url, provided, name);
}

/* Publish only a complete file, and never replace an existing destination. */
const char *save_resource(resource_t *r, const char *path)
{
    if (ciel_file_current(path, -1) != 1)
        return "Choose a different name: destination exists or is unavailable";
    if (r->partial_path[0]) {
        if (!strcmp(r->partial_path, path))
            return "Choose a different name: destination exists or is unavailable";
        if (!ciel_rename(r->partial_path, path)) {
            r->partial_path[0] = 0;
            return NULL;
        }
    }
    char temp[CIEL_PATH_MAX], buffer[4096];
    const char *slash = strrchr(path, '/');
    if (!slash || slash - path + 26 >= (int)sizeof(temp))
        return "Invalid destination";
    unsigned dir = slash + 1 - path;
    memcpy(temp, path, dir);
    strcpy(temp + dir, ".surftable-");
    ciel_u32(temp + strlen(temp), ciel_getpid());
    if (!strcmp(temp, path))
        return "Choose a different name: destination exists or is unavailable";
    int src_fd = r->partial_path[0] ? ciel_open(r->partial_path) : r->fd;
    if (!r->data && src_fd < 0)
        return "Download source unavailable";
    int fd = ciel_open_flags(temp, CIEL_O_RDWR | CIEL_O_STAGED);
    if (fd < 0) {
        if (r->partial_path[0] && src_fd >= 0)
            ciel_close(src_fd);
        return ciel_strerror(fd);
    }
    unsigned pos = 0;
    if (!r->data && ciel_seek(src_fd, 0) < 0)
        goto failed;
    while (pos < r->size) {
        unsigned want = r->size - pos;
        if (want > sizeof(buffer)) want = sizeof(buffer);
        const char *data = r->data ? r->data + pos : buffer;
        if (!r->data) {
            int n = ciel_read(src_fd, buffer, want);
            if (n <= 0) goto failed;
            want = n;
        }
        while (want) {
            int n = ciel_write(fd, data, want);
            if (n <= 0) goto failed;
            want -= n;
            pos += n;
            data += n;
        }
    }
    if (!ciel_publish_file(path, -1, fd)) {
        if (r->partial_path[0]) {
            if (src_fd >= 0)
                ciel_close(src_fd);
            ciel_unlink(r->partial_path);
            r->partial_path[0] = 0;
        }
        return NULL;
    }
failed:
    if (r->partial_path[0] && src_fd >= 0)
        ciel_close(src_fd);
    ciel_close(fd);
    return "Save failed: check available space and destination";
}
