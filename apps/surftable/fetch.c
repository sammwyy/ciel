#include "fetch.h"
#include <ciel/api.h>
#include <ciel/http.h>
#include <ciel/string.h>
#include <ciel/version.h>
#include <ctype.h>

static int dl_fd = -1;

static void close_partial(fetch_t *f, bool unlink_file)
{
    if (dl_fd >= 0) {
        ciel_close(dl_fd);
        dl_fd = -1;
    }
    if (unlink_file && f->partial_path[0]) {
        ciel_unlink(f->partial_path);
        f->partial_path[0] = 0;
    }
}

static int fail(fetch_t *f, const char *error)
{
    close_partial(f, true);
    ciel_strlcpy(f->error, error, sizeof(f->error));
    return 1;
}

static int ensure_partial(fetch_t *f)
{
    if (dl_fd >= 0)
        return 0;
    char base[CIEL_NAME_MAX], cand[CIEL_NAME_MAX], path[CIEL_PATH_MAX];
    fetch_suggest_name(f->effective[0] ? f->effective : f->url, f->filename, base);
    size_t blen = strlen(base);
    if (blen > CIEL_NAME_MAX - 24)
        base[CIEL_NAME_MAX - 24] = 0;
    for (unsigned attempt = 0; attempt < 64; attempt++) {
        ciel_strlcpy(cand, base, sizeof(cand));
        if (attempt) {
            size_t len = strlen(cand);
            cand[len++] = '-';
            ciel_u32(cand + len, attempt + 1);
        }
        if (strlen(cand) + 16 >= sizeof(cand))
            return fail(f, "Download filename too long");
        strcat(cand, ".partialdownload");
        if (ciel_path(CIEL_PATH_DOWNLOADS, cand, path, sizeof(path)))
            return fail(f, "Downloads folder unavailable");
        int fd = ciel_open_flags(path, CIEL_O_WRONLY | CIEL_O_CREAT | CIEL_O_EXCL);
        if (fd >= 0) {
            dl_fd = fd;
            ciel_strlcpy(f->partial_path, path, sizeof(f->partial_path));
            break;
        }
        if (fd != CIEL_ERR_EXISTS)
            return fail(f, "Cannot create partial download");
    }
    if (dl_fd < 0)
        return fail(f, "Cannot create partial download");
    /* If a LOAD_PAGE response revealed binary bytes mid-stream, flush already
     * staged prefix bytes into the .partialdownload file before continuing. */
    if (f->size > 0) {
        if (ciel_seek(1, 0) < 0)
            return fail(f, "Cannot copy download prefix");
        char buf[4096];
        unsigned left = f->size;
        while (left) {
            unsigned want = left > sizeof(buf) ? sizeof(buf) : left;
            int r = ciel_read(1, buf, want);
            if (r <= 0)
                return fail(f, "Cannot copy download prefix");
            const char *p = buf;
            int rem = r;
            while (rem > 0) {
                int w = ciel_write(dl_fd, p, rem);
                if (w <= 0)
                    return fail(f, "Not enough storage for download");
                p += w;
                rem -= w;
            }
            left -= (unsigned)r;
        }
    }
    f->mode = LOAD_FILE;
    f->dl_ready = 1;
    return 0;
}

static int wait_decision_if_capped(fetch_t *f)
{
    if (f->dl_decision == DL_DECISION_CANCEL)
        return fail(f, "Download canceled");
    if (f->pre_cap && f->size >= f->pre_cap && f->dl_decision == DL_DECISION_NONE) {
        f->dl_paused = 1;
        while (f->dl_decision == DL_DECISION_NONE)
            ciel_wait_many(NULL, 0, 20);
        f->dl_paused = 0;
        if (f->dl_decision == DL_DECISION_CANCEL)
            return fail(f, "Download canceled");
    }
    return 0;
}

static int receive(void *context, const void *data, unsigned bytes)
{
    fetch_t *f = context;
    if (bytes > f->limit - f->size)
        return fail(f, "Resource too large");
    if (f->mode == LOAD_PAGE && !f->local && memchr(data, 0, bytes))
        f->binary = true;
    bool is_download = f->mode == LOAD_FILE ||
                       (f->mode == LOAD_PAGE && (f->attachment || f->binary));
    if (is_download) {
        if (ensure_partial(f))
            return 1;
        if (wait_decision_if_capped(f))
            return 1;
    }
    /* Live profiles can be RAM-backed. Leave headroom for the window,
     * file-backed page faults and the next user action. */
    if ((f->size >> 15) != ((f->size + bytes) >> 15)) {
        ciel_load_info_t info;
        if (!ciel_loadinfo(&info) && info.memory_free_kib < 512)
            return fail(f, "Not enough free memory to continue");
    }
    int out_fd = dl_fd >= 0 ? dl_fd : 1;
    const char *p = data;
    while (bytes) {
        int n = ciel_write(out_fd, p, bytes);
        if (n <= 0)
            return fail(f, dl_fd >= 0 ? "Not enough storage for download" : "Not enough storage for this page");
        f->size += n;
        p += n;
        bytes -= n;
    }
    if (dl_fd >= 0 && wait_decision_if_capped(f))
        return 1;
    return 0;
}

static void request(void *context, bool secure, const char *host, const char *path)
{
    fetch_t *f = context;
    if (!f->size) {
        f->plain = f->latin = f->attachment = f->binary = false;
        f->filename[0] = 0;
        f->content_length = 0;
    }
    size_t n = secure ? 8 : 7;
    if (n + strlen(host) + strlen(path) >= sizeof(f->effective)) {
        fail(f, "Address too long");
        return;
    }
    strcpy(f->effective, secure ? "https://" : "http://");
    strcat(f->effective, host);
    strcat(f->effective, path);
}

static int header(void *context, const char *line)
{
    fetch_t *f = context;
    if (f->size)
        return 0;
    char value[256];
    ciel_strlcpy(value, line, sizeof(value));
    for (char *s = value; *s; s++)
        *s = tolower(*s);
    if (!strncmp(value, "content-length:", 15)) {
        const char *p = value + 15;
        while (isspace(*p)) p++;
        uint32_t total = 0;
        while (*p >= '0' && *p <= '9') {
            uint32_t d = (uint32_t)(*p++ - '0');
            if (total > (UINT32_MAX - d) / 10) { total = 0; break; }
            total = total * 10 + d;
        }
        f->content_length = total;
    } else if (!strncmp(value, "content-type:", 13)) {
        f->latin = strstr(value, "iso-8859-1") || strstr(value, "windows-1252");
        char *type = value + 13;
        while (isspace(*type)) type++;
        type[strcspn(type, " \t;")] = 0;
        f->plain = !strcmp(type, "text/plain");
        f->binary = *type && !f->plain && strcmp(type, "text/html") && strcmp(type, "application/xhtml+xml");
    } else if (!strncmp(value, "content-disposition:", 20)) {
        char *kind = value + 20;
        while (isspace(*kind)) kind++;
        f->attachment = !strncmp(kind, "attachment", 10);
        const char *param_star = strstr(kind, "filename*=");
        if (param_star) {
            const char *name = line + (param_star - value) + 10;
            while (isspace(*name)) name++;
            const char *q1 = strchr(name, '\'');
            const char *q2 = q1 ? strchr(q1 + 1, '\'') : NULL;
            if (q2) name = q2 + 1;
            size_t n = strcspn(name, "; \t\r\n");
            if (n && n < sizeof(f->filename)) {
                memcpy(f->filename, name, n);
                f->filename[n] = 0;
            }
        } else {
            const char *param = strstr(kind, "filename=");
            if (param) {
                const char *name = line + (param - value) + 9;
                while (isspace(*name)) name++;
                bool quoted = *name == '"';
                if (quoted) name++;
                size_t n = strcspn(name, quoted ? "\"" : "; \t");
                if (n && n < sizeof(f->filename)) {
                    memcpy(f->filename, name, n);
                    f->filename[n] = 0;
                }
            }
        }
    }
    return 0;
}

int main(void)
{
    if (ciel_shared_size(0) != sizeof(fetch_t))
        return 1;
    fetch_t *f = ciel_shared_map(0, CIEL_MAP_READ | CIEL_MAP_WRITE);
    if (!f || f->url[URL_SIZE - 1] || f->form[FORM_BYTES - 1])
        return 1;
    if (f->local) {
        char buffer[4096];
        int n;
        while ((n = ciel_read(2, buffer, sizeof(buffer))) > 0)
            if (receive(f, buffer, n))
                return 1;
        if (n < 0)
            return fail(f, "Cannot read local file");
        strcpy(f->effective, f->url);
    } else {
        ciel_http_options_t opt = {
            .url = f->url, .agent = "Surftable/" CIEL_VERSION " (Ciel)",
            .redirects = 5, .follow = f->mode == LOAD_PAGE || f->mode == LOAD_FILE, .context = f,
            .request = request, .header = header, .body = receive
        };
        const char *error = NULL;
        int code = f->post ? http_post_form(&opt, f->form, f->limit, &error) :
                             ciel_http_download(&opt, f->limit, &error);
        if (*f->error) {
            close_partial(f, true);
            return 1;
        }
        if (code < 0)
            return fail(f, error ? error : "Request failed");
        if (code >= 300 && (f->mode != LOAD_PAGE || !f->size || f->binary || f->attachment)) {
            char message[56] = "HTTP ";
            ciel_u32(message + 5, code);
            strcat(message, code == 404 ? " - Page not found" : code >= 500 ?
                   " - Server unavailable" : " - Request failed");
            return fail(f, message);
        }
    }
    if (f->mode == LOAD_PAGE && (f->attachment || f->binary))
        f->mode = LOAD_FILE;
    if (f->mode == LOAD_FILE) {
        if (ensure_partial(f))
            return 1;
        close_partial(f, false);
        return 0;
    }
    if (f->mode == LOAD_MEDIA)
        return 0;
    return ciel_write(1, "", 1) == 1 ? 0 : fail(f, "Cannot finish page");
}
