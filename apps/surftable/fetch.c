#include "fetch.h"
#include <ciel/api.h>
#include <ciel/http.h>
#include <ciel/string.h>
#include <ciel/version.h>
#include <ctype.h>

static int fail(fetch_t *f, const char *error)
{
    ciel_strlcpy(f->error, error, sizeof(f->error));
    return 1;
}

static int receive(void *context, const void *data, unsigned bytes)
{
    fetch_t *f = context;
    if (bytes > f->limit - f->size)
        return fail(f, "Resource too large");
    if (f->mode == LOAD_PAGE && !f->local && memchr(data, 0, bytes))
        f->binary = true;
    /* Live profiles can be RAM-backed. Leave headroom for the window,
     * file-backed page faults and the next user action. */
    if ((f->size >> 15) != ((f->size + bytes) >> 15)) {
        ciel_load_info_t info;
        if (!ciel_loadinfo(&info) && info.memory_free_kib < 512)
            return fail(f, "Not enough free memory to continue");
    }
    const char *p = data;
    while (bytes) {
        int n = ciel_write(1, p, bytes);
        if (n <= 0)
            return fail(f, "Not enough storage for this page");
        f->size += n;
        p += n;
        bytes -= n;
    }
    return 0;
}

static void request(void *context, bool secure, const char *host, const char *path)
{
    fetch_t *f = context;
    if (!f->size) {
        f->plain = f->latin = f->attachment = f->binary = false;
        f->filename[0] = 0;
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
    if (!strncmp(value, "content-type:", 13)) {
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
        if (*f->error)
            return 1;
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
    if (f->mode == LOAD_FILE || f->mode == LOAD_MEDIA)
        return 0;
    return ciel_write(1, "", 1) == 1 ? 0 : fail(f, "Cannot finish page");
}
