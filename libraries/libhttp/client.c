#include <ciel/api.h>
#include <ciel/apps.h>
#include <deflate.h>
#include <ciel/http.h>
#include <ciel/string.h>
#include <ciel/tls_client.h>
#include <ciel/transport.h>
#include <ciel/version.h>

static ciel_http_options_t opt;
static char host[128], path[2048], location[2048], line[4096];
static const char *form;
static char block[CIEL_NET_BLOCK];
static int pos, end, status;
static bool secure, busy, via_http_proxy;
static ciel_http_proxy_t active_proxy;
static unsigned expanded_limit;
static int stream = -1;
static ciel_tls_t *tls;
static const char *failure;

static int problem(const char *message)
{
    failure = message;
    return -1;
}

static bool matches(const char *s, const char *key);

static bool parse_url(const char *url, bool redirect)
{
    bool https = matches(url, "https://");
    bool absolute = https || matches(url, "http://");
    if (!redirect && !absolute)
        return false;
    if (absolute)
        secure = https;
    unsigned used = 0;
    if (absolute || !redirect || !strncmp(url, "//", 2)) {
        url += https ? 8 : absolute ? 7 : !strncmp(url, "//", 2) ? 2 : 0;
        unsigned n = 0;
        while (*url && *url != '/' && *url != '?' && *url != '#') {
            if (n + 1 >= sizeof(host) || *url <= ' ' || *url == '@')
                return false;
            host[n++] = *url++;
        }
        host[n] = 0;
        if (!n || host[n - 1] == ':')
            return false;
        if (*url != '/')
            path[used++] = '/';
    } else if (*url != '/') {
        for (const char *p = url; *p && *p != '/'; p++)
            if (*p == ':')
                return false;
        for (unsigned i = 0; path[i] && path[i] != '?'; i++)
            if (path[i] == '/')
                used = i + 1;
    }
    while (*url && *url != '#') {
        if (used + 1 >= sizeof(path) || (unsigned char)*url <= ' ')
            return false;
        path[used++] = *url++;
    }
    path[used] = 0;
    return used != 0;
}

static int more(void)
{
    if (pos == end && end > 0) {
        pos = 0;
        end = tls ? ciel_tls_read(tls, block, sizeof(block)) :
                    ciel_stream_receive(stream, block, sizeof(block));
    }
    return end - pos;
}

static int read_line(void)
{
    unsigned n = 0;
    while (more() > 0) {
        char c = block[pos++];
        if (c == '\n') {
            if (n && line[n - 1] == '\r')
                n--;
            line[n] = 0;
            return n;
        }
        if (!c || n + 1 >= sizeof(line))
            break;
        line[n++] = c;
    }
    return -1;
}

static bool matches(const char *s, const char *key)
{
    while (*key) {
        char c = *s++;
        if (c >= 'A' && c <= 'Z')
            c += 'a' - 'A';
        if (c != *key++)
            return false;
    }
    return true;
}

static bool length_value(const char *p, bool hex, uint64_t *size)
{
    uint64_t n = 0;
    const char *start = p;
    while (*p) {
        unsigned digit;
        if (*p >= '0' && *p <= '9') digit = *p - '0';
        else if (hex && *p >= 'a' && *p <= 'f') digit = *p - 'a' + 10;
        else if (hex && *p >= 'A' && *p <= 'F') digit = *p - 'A' + 10;
        else break;
        if (n > (hex ? UINT64_MAX / 16 : UINT64_MAX / 10))
            return false;
        n *= hex ? 16 : 10;
        if (n > UINT64_MAX - digit)
            return false;
        n += digit;
        p++;
    }
    if (p == start)
        return false;
    while (*p == ' ' || *p == '\t')
        p++;
    *size = n;
    return !*p || (hex && *p == ';');
}

typedef struct {
    bool chunked, known, persistent, partial, encoded, gzip, encoding_seen;
    uint64_t length, first, last, total;
    char tag[128];
} response_t;

static bool content_range(response_t *r, char *v)
{
    if (r->partial || !matches(v, "bytes "))
        return false;
    char *dash = strchr(v+6, '-');
    char *slash = dash ? strchr(dash+1, '/') : NULL;
    if (!slash)
        return false;
    *dash = *slash = 0;
    r->partial = length_value(v+6, false, &r->first) &&
                 length_value(dash+1, false, &r->last) &&
                 length_value(slash+1, false, &r->total) && r->last < r->total;
    return r->partial;
}

static int headers(response_t *r, bool ranged)
{
    int code = 0;
    location[0] = 0;
    for (;;) {
        int n = read_line();
        if (n < 0)
            return -1;
        if (opt.header && opt.header(opt.context, line))
            return -1;
        if (!n)
            return code;
        if (!code) {
            if (n < 12 || (strncmp(line, "HTTP/1.0 ", 9) && strncmp(line, "HTTP/1.1 ", 9)))
                return -1;
            if (n > 12 && line[12] != ' ')
                return -1;
            for (unsigned i = 9; i < 12; i++) {
                if (line[i] < '0' || line[i] > '9')
                    return -1;
                code = code * 10 + line[i] - '0';
            }
            if (code < 100 || code > 599)
                return -1;
            r->persistent = line[7] == '1';
            continue;
        }
        char *v = line;
        while (*v && *v != ':')
            v++;
        if (!*v)
            return -1;
        *v++ = 0;
        while (*v == ' ' || *v == '\t')
            v++;
        if (matches(line, "content-length") && strlen(line) == 14) {
            uint64_t size;
            if (!length_value(v, false, &size) || (r->known && r->length != size))
                return -1;
            r->known = true;
            r->length = size;
        } else if (matches(line, "transfer-encoding") && strlen(line) == 17) {
            if (r->chunked || !matches(v, "chunked") || v[7])
                return -1;
            r->chunked = true;
        } else if (ranged && code == 206 && matches(line, "content-range") && !line[13]) {
            if (!content_range(r, v))
                return -1;
        } else if (matches(line, "connection") && !line[10]) {
            if (!matches(v, "keep-alive") || v[10])
                r->persistent = false;
        } else if (matches(line, "content-encoding") && !line[16]) {
            if (r->encoding_seen)
                return -1;
            r->encoding_seen = true;
            r->gzip = matches(v, "gzip") && !v[4];
            if (!matches(v, "identity") || v[8])
                r->encoded = true;
        } else if (matches(line, "etag") && !line[4]) {
            if (*r->tag || !*v)
                return -1;
            if (ciel_strlcpy(r->tag, v, sizeof(r->tag)) >= sizeof(r->tag))
                r->tag[0] = '!'; /* Too long for If-Range. */
        } else if (matches(line, "location") && strlen(line) == 8 &&
                   ciel_strlcpy(location, v, sizeof(location)) >= sizeof(location))
            return -1;
    }
}

typedef struct {
    response_t *response;
    uint64_t left;
    bool trailer, done, interrupted;
} source_t;

static int pull(void *context, void *dst, unsigned size)
{
    source_t *src = context;
    response_t *r = src->response;
    if (src->done || (r->known && !src->left))
        return 0;
    if (r->chunked && !src->left) {
        if (src->trailer && read_line() != 0)
            return problem("invalid chunk ending");
        if (read_line() < 0 || !length_value(line, true, &src->left))
            return problem("invalid HTTP chunk");
        src->trailer = true;
        if (!src->left) {
            int n;
            while ((n = read_line()) > 0) {}
            src->done = true;
            return n ? problem("incomplete trailer") : 0;
        }
    }
    int n = more();
    if (n <= 0) {
        src->interrupted = true;
        return !n && !r->known && !r->chunked ? 0 : problem("incomplete response");
    }
    if ((unsigned)n > size)
        n = size;
    if ((r->known || r->chunked) && src->left < (unsigned)n)
        n = src->left;
    if (dst)
        memcpy(dst, block + pos, n);
    pos += n;
    if (r->known || r->chunked)
        src->left -= n;
    return n;
}

static int deliver(void *context, const void *data, unsigned n)
{
    (void)context;
    return opt.body && opt.body(opt.context, data, n) ? problem("body callback cancelled") : 0;
}

static int body(source_t *src)
{
    if (expanded_limit && src->response->encoded) {
        if (!src->response->gzip)
            return problem("unsupported content encoding");
        if (deflate_decode((codec_stream_t){src, pull, deliver}, DEFLATE_GZIP, expanded_limit))
            return failure ? -1 : problem("invalid or oversized gzip response");
        return 0;
    }
    int n;
    while ((n = pull(src, NULL, sizeof(block))) > 0)
        if (deliver(NULL, block + pos - n, n))
            return -1;
    return n;
}

static void parse_proxy_file(const char *path, ciel_http_proxy_t *out)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    char buf[1024];
    int n = ciel_read(fd, buf, sizeof(buf) - 1);
    ciel_close(fd);
    if (n <= 0)
        return;
    buf[n] = 0;
    char *p = buf;
    while (*p) {
        char *eol = p;
        while (*eol && *eol != '\n' && *eol != '\r')
            eol++;
        char saved = *eol;
        *eol = 0;
        if (!strncmp(p, "proxy_enabled=", 14))
            out->enabled = p[14] == '1';
        else if (!strncmp(p, "proxy_http=", 11))
            ciel_strlcpy(out->http_proxy, p + 11, sizeof(out->http_proxy));
        else if (!strncmp(p, "proxy_https=", 12))
            ciel_strlcpy(out->https_proxy, p + 12, sizeof(out->https_proxy));
        else if (!strncmp(p, "proxy_bypass=", 13))
            ciel_strlcpy(out->bypass, p + 13, sizeof(out->bypass));
        if (!saved)
            break;
        p = eol + 1;
        while (*p == '\n' || *p == '\r')
            p++;
    }
}

void ciel_http_proxy_load(ciel_http_proxy_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    char path[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_PATH_CONFIG, "network.conf", path, sizeof(path)))
        parse_proxy_file(path, out);
    if (!ciel_path(CIEL_PATH_USER_CONFIG, "network.conf", path, sizeof(path)))
        parse_proxy_file(path, out);
}

int ciel_http_proxy_save(const ciel_http_proxy_t *cfg)
{
    if (!cfg)
        return CIEL_ERR_INVALID;
    char dir[CIEL_PATH_MAX], path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_PATH_USER_CONFIG, NULL, dir, sizeof(dir)) ||
        ciel_path(CIEL_PATH_USER_CONFIG, "network.conf", path, sizeof(path)))
        return CIEL_ERR_IO;
    ciel_mkdir(dir);
    char out[768];
    unsigned used = 0;
    const char *parts[] = {
        "proxy_enabled=", cfg->enabled ? "1\n" : "0\n",
        "proxy_http=", cfg->http_proxy, "\n",
        "proxy_https=", cfg->https_proxy, "\n",
        "proxy_bypass=", cfg->bypass, "\n"
    };
    for (unsigned i = 0; i < sizeof(parts) / sizeof(*parts); i++)
        used += ciel_strlcpy(out + used, parts[i], sizeof(out) - used);
    return ciel_replace_file(path, -1, out, used);
}

static bool host_bypassed(const char *name, const char *list)
{
    if (!list || !*list)
        return false;
    size_t nlen = strlen(name);
    const char *p = list;
    while (*p) {
        while (*p == ' ' || *p == '\t' || *p == ',')
            p++;
        const char *start = p;
        while (*p && *p != ',')
            p++;
        const char *endp = p;
        while (endp > start && (endp[-1] == ' ' || endp[-1] == '\t'))
            endp--;
        size_t len = (size_t)(endp - start);
        if (!len)
            continue;
        if (len == 1 && *start == '*')
            return true;
        if (*start == '.') {
            if (nlen >= len && !strncmp(name + nlen - len, start, len))
                return true;
        } else if (nlen == len && !strncmp(name, start, len))
            return true;
    }
    return false;
}

static void disconnect(void)
{
    if (tls) {
        ciel_tls_close(tls);
        tls = NULL;
    } else if (stream >= 0)
        ciel_stream_disconnect(stream);
    stream = -1;
    via_http_proxy = false;
}

static int connect_host(void)
{
    via_http_proxy = false;
    char name[sizeof(host)], endpoint[sizeof(host)];
    ciel_strlcpy(name, host, sizeof(name));
    unsigned n = 0;
    if (name[0] == '[') {
        const char *close = strchr(name, ']');
        if (secure || !close || (close[1] && close[1] != ':'))
            return problem("invalid host");
        n = close + 1 - name;
    } else {
        while (name[n] && name[n] != ':')
            n++;
    }
    const char *port = name[n] ? host + n : secure ? ":443" : ":80";
    name[n] = 0;
    if (n + strlen(port) >= sizeof(endpoint))
        return problem("host too long");
    memcpy(endpoint, name, n);
    ciel_strlcpy(endpoint + n, port, sizeof(endpoint) - n);
    unsigned len = strlen(endpoint);
    /* Override routing only. The URL still determines SNI, Host and identity. */
    if (opt.resolve && !strncmp(opt.resolve, endpoint, len) && opt.resolve[len] == ':') {
        const char *address = opt.resolve + len + 1;
        n = ciel_strlcpy(endpoint, address, sizeof(endpoint));
        if (!n || n + strlen(port) >= sizeof(endpoint))
            return problem("invalid address override");
        ciel_strlcpy(endpoint + n, port, sizeof(endpoint) - n);
    } else if (active_proxy.enabled && !host_bypassed(name, active_proxy.bypass)) {
        const char *proxy = secure && active_proxy.https_proxy[0]
                                ? active_proxy.https_proxy
                                : active_proxy.http_proxy;
        if (proxy && *proxy) {
            if (!secure) {
                stream = ciel_stream_dial(proxy);
                if (stream < 0)
                    return problem("proxy connection failed");
                via_http_proxy = true;
                return 0;
            }
            int pfd = ciel_stream_dial(proxy);
            if (pfd < 0)
                return problem("proxy connection failed");
            char creq[320];
            unsigned clen = 0;
            const char *cparts[] = {
                "CONNECT ", endpoint, " HTTP/1.1\r\nHost: ", endpoint,
                "\r\nProxy-Connection: Keep-Alive\r\n\r\n"
            };
            for (unsigned i = 0; i < sizeof(cparts) / sizeof(*cparts); i++)
                clen += ciel_strlcpy(creq + clen, cparts[i], sizeof(creq) - clen);
            unsigned sent = 0;
            while (sent < clen) {
                int w = ciel_stream_transmit(pfd, creq + sent, clen - sent);
                if (w <= 0) {
                    ciel_stream_disconnect(pfd);
                    return problem("proxy CONNECT write failed");
                }
                sent += (unsigned)w;
            }
            /* Read CONNECT response headers until blank line (\r\n\r\n). */
            char cresp[512];
            unsigned rlen = 0;
            bool ok200 = false, done_hdr = false;
            while (!done_hdr && rlen + 1 < sizeof(cresp)) {
                int got = ciel_stream_receive(pfd, cresp + rlen, 1);
                if (got <= 0)
                    break;
                rlen++;
                cresp[rlen] = 0;
                if (rlen >= 4 && !memcmp(cresp + rlen - 4, "\r\n\r\n", 4))
                    done_hdr = true;
            }
            if (done_hdr && rlen >= 12 &&
                (!strncmp(cresp, "HTTP/1.1 200", 12) || !strncmp(cresp, "HTTP/1.0 200", 12)))
                ok200 = true;
            if (!ok200) {
                ciel_stream_disconnect(pfd);
                return problem("proxy CONNECT refused");
            }
            int r = ciel_tls_open_fd(&tls, name, pfd, opt.ca);
            if (r) {
                ciel_stream_disconnect(pfd);
                return problem(ciel_tls_error(r));
            }
            return 0;
        }
    }
    if (!secure) {
        stream = ciel_stream_dial(endpoint);
        if (stream < 0)
            return problem("connection failed");
        return 0;
    }
    int r = ciel_tls_open(&tls, name, endpoint, opt.ca);
    if (r)
        return problem(ciel_tls_error(r));
    return 0;
}

static int transmit(const char *data, unsigned size)
{
    if (tls)
        return ciel_tls_write(tls, data, size) ? problem("TLS write failed") : 0;
    while (size) {
        int n = ciel_stream_transmit(stream, data, size);
        if (n <= 0)
            return problem("HTTP write failed");
        data += n;
        size -= n;
    }
    return 0;
}

static int request(const char *agent, const ciel_http_range_t *range, bool keep, const char *tag)
{
    if (!tls && stream < 0 && connect_host())
        return -1;
    char first[11] = "", last[11] = "";
    if (range) {
        ciel_u32(first, range->first);
        ciel_u32(last, range->last);
    }
    char length[11] = "";
    if (form)
        ciel_u32(length, strlen(form));
    const char *parts[] = {form ? "POST " : opt.head ? "HEAD " : "GET ",
                           via_http_proxy ? "http://" : "",
                           via_http_proxy ? host : "",
                           path, " HTTP/1.1\r\nHost: ",
                           host, "\r\nUser-Agent: ", agent,
                           form ? "\r\nContent-Type: application/x-www-form-urlencoded\r\nContent-Length: " : "", length,
                           expanded_limit && !range ? "\r\nAccept-Encoding: gzip" : "\r\nAccept-Encoding: identity",
                           range ? "\r\nRange: bytes=" : "", first, range ? "-" : "", last,
                           *tag ? "\r\nIf-Range: " : "", tag,
                           keep ? "\r\n\r\n" : "\r\nConnection: close\r\n\r\n"};
    unsigned used = 0;
    for (unsigned i = 0; i < sizeof(parts) / sizeof(*parts); i++) {
        unsigned size = ciel_strlcpy(line + used, parts[i], sizeof(line) - used);
        if (size >= sizeof(line) - used)
            return problem("request too long");
        used += size;
    }
    if (transmit(line, used) || (form && *form && transmit(form, strlen(form))))
        return -1;
    end = tls ? ciel_tls_read(tls, block, sizeof(block)) :
                ciel_stream_receive(stream, block, sizeof(block));
    return 0;
}

/* Only a quoted strong validator may be sent back in an If-Range header. */
static bool strong_tag(const char *s)
{
    if (*s++ != '"')
        return false;
    while (*s && *s != '"') {
        if ((unsigned char)*s < 33 || *s == 127)
            return false;
        s++;
    }
    return *s == '"' && !s[1];
}

static int transfer(const ciel_http_range_t *range, unsigned count, unsigned retries,
                    const char *const *paths, unsigned extra)
{
    char tag[128] = "";
    ciel_http_range_t resume;
    uint64_t total = 0;
    const char *agent = opt.agent ? opt.agent : "Ciel/" CIEL_VERSION;
    if (!*agent || strlen(agent) >= CIEL_HTTP_AGENT_MAX)
        return problem("invalid user agent");
    for (const char *p = agent; *p; p++)
        if (*p < ' ' || *p > '~')
            return problem("invalid user agent");
    if (!parse_url(opt.url, false))
        return problem("expected http:// or https://HOST[:PORT]/PATH");
    for (;;) {
        if (opt.request)
            opt.request(opt.context, secure, host, path);
        pos = 0;
        if (request(agent, range, count > 1 || extra, tag))
            return -1;
        if (end <= 0)
            return problem(end == CIEL_ERR_BUSY ? "HTTP connection busy" : "request failed or timed out");
        response_t r = {0};
        int code = headers(&r, range != NULL);
        if (code < 200 || (r.chunked && r.known))
            return problem("invalid or incomplete HTTP response");
        if (opt.follow && *location && (code == 301 || code == 302 || code == 303 ||
                                        code == 307 || code == 308)) {
            if (form && (code == 307 || code == 308))
                return problem("refusing to resend form");
            form = NULL;
            if (*tag)
                return problem("redirect during partial transfer");
            if (!opt.redirects)
                return problem("too many redirects");
            opt.redirects--;
            disconnect();
            if (secure && matches(location, "http://"))
                return problem("refusing HTTPS downgrade");
            if (!parse_url(location, true))
                return problem("invalid redirect");
            continue;
        }
        status = code;
        source_t src = {.response = &r, .left = r.length};
        if (range) {
            if (code != 206 || !r.partial || r.encoded || !r.known ||
                r.first != range->first || r.last != range->last ||
                r.length != r.last - r.first + 1)
                return problem("incorrect HTTP byte range");
            if (*tag && (r.total != total || strcmp(tag, r.tag)))
                return problem("resource changed during transfer");
            if (count > 1 && !*tag) {
                if (!strong_tag(r.tag))
                    return problem("missing strong ETag");
                ciel_strlcpy(tag, r.tag, sizeof(tag));
                total = r.total;
            }
        } else if (opt.head || code == 204 || code == 304 || (opt.skip_error_body && code >= 400)) {
            return 0;
        }
        if (body(&src)) {
            if (!retries || !src.interrupted || !r.known || r.encoded || !src.left ||
                r.length > UINT32_MAX || !strong_tag(r.tag) || (!range && code != 200))
                return -1;
            if (!range) {
                total = r.length;
                ciel_strlcpy(tag, r.tag, sizeof(tag));
            }
            /* Only bytes actually accepted by the sink are committed. */
            resume = (ciel_http_range_t){total - src.left, total - 1};
            range = &resume;
            count = 1;
            retries--;
            failure = NULL;
            disconnect();
            continue;
        }
        if (range == &resume)
            status = 200;
        if (range && --count)
            range++;
        else if (extra && code == 200) {
            const char *next = *paths++;
            extra--;
            if (!next || next[0] != '/' || next[1] == '/' || !parse_url(next, true))
                return problem("invalid batch path");
        } else
            return 0;
        if (!r.persistent || (!r.known && !r.chunked) || pos != end)
            disconnect();
    }
}

static int fetch(const ciel_http_options_t *options, const ciel_http_range_t *range,
                 unsigned count, unsigned retries, unsigned limit,
                 const char *const *paths, unsigned extra, const char **error)
{
    if (!options || !options->url || busy) {
        if (error)
            *error = busy ? "HTTP transfer in progress" : "invalid HTTP request";
        return -1;
    }
    busy = true;
    opt = *options;
    failure = NULL;
    expanded_limit = limit;
    ciel_http_proxy_load(&active_proxy);
    int result = transfer(range, count, retries, paths, extra);
    disconnect();
    if (error)
        *error = failure;
    opt = (ciel_http_options_t){0};
    busy = false;
    return result ? -1 : status;
}

int ciel_http_fetch(const ciel_http_options_t *options, const char **error)
{
    return fetch(options, NULL, 0, 0, 0, NULL, 0, error);
}

int ciel_http_download(const ciel_http_options_t *options, unsigned limit, const char **error)
{
    return fetch(options, NULL, 0, 2, limit, NULL, 0, error);
}

int http_post_form(const ciel_http_options_t *options, const char *encoded,
                   unsigned limit, const char **error)
{
    if (!options || !encoded || options->head || busy) {
        if (error)
            *error = "invalid form request";
        return -1;
    }
    form = encoded;
    int result = fetch(options, NULL, 0, 0, limit, NULL, 0, error);
    form = NULL;
    return result;
}

int ciel_http_batch(const ciel_http_options_t *options, const char *const *paths,
                    unsigned extra, const char **error)
{
    if (!options || options->head || options->follow || (extra && !paths)) {
        if (error)
            *error = "invalid batch";
        return -1;
    }
    return fetch(options, NULL, 0, 0, 0, paths, extra, error);
}

int ciel_http_ranges(const ciel_http_options_t *options, const ciel_http_range_t *ranges,
                     unsigned count, const char **error)
{
    if (error)
        *error = "invalid HTTP range";
    if (!options || options->head || !ranges || !count)
        return -1;
    for (unsigned i = 0; i < count; i++)
        if (ranges[i].first > ranges[i].last)
            return -1;
    return fetch(options, ranges, count, 0, 0, NULL, 0, error);
}
