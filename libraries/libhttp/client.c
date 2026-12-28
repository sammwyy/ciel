#include <ciel/api.h>
#include <ciel/http.h>
#include <ciel/string.h>
#include <ciel/tls_client.h>
#include <ciel/transport.h>
#include <ciel/version.h>

static ciel_http_options_t opt;
static char host[128], path[256], location[384], line[1024];
static char block[CIEL_NET_BLOCK];
static int pos, end, status;
static bool secure, busy;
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
    bool chunked, known, persistent, partial, encoded;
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
        } else if (ranged && matches(line, "connection") && !line[10]) {
            if (!matches(v, "keep-alive") || v[10])
                r->persistent = false;
        } else if (ranged && matches(line, "content-encoding") && !line[16]) {
            if (!matches(v, "identity") || v[8])
                r->encoded = true;
        } else if (ranged && code == 206 && matches(line, "etag") && !line[4]) {
            if (*r->tag || !*v || ciel_strlcpy(r->tag, v, sizeof(r->tag)) >= sizeof(r->tag))
                return -1;
        } else if (matches(line, "location") && strlen(line) == 8 &&
                   ciel_strlcpy(location, v, sizeof(location)) >= sizeof(location))
            return -1;
    }
}

static int body(bool chunked, bool known, uint64_t left)
{
    for (;;) {
        if (chunked) {
            if (read_line() < 0 || !length_value(line, true, &left))
                return problem("invalid HTTP chunk");
            if (!left) {
                int n;
                while ((n = read_line()) > 0) {}
                return n ? problem("incomplete trailer") : 0;
            }
        }
        while (left || (!known && !chunked)) {
            int n = more();
            if (n <= 0)
                return !n && !known && !chunked ? 0 : problem("incomplete response");
            if ((known || chunked) && left < (unsigned)n)
                n = (int)left;
            if (opt.body && opt.body(opt.context, block + pos, n))
                return problem("body callback cancelled");
            pos += n;
            if (known || chunked)
                left -= n;
        }
        if (!chunked)
            return 0;
        if (read_line() != 0)
            return problem("invalid chunk ending");
    }
}

static void disconnect(void)
{
    if (tls) {
        ciel_tls_close(tls);
        tls = NULL;
    } else if (stream >= 0)
        ciel_stream_disconnect(stream);
    stream = -1;
}

static int connect_host(void)
{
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

static int request(const char *agent, const ciel_http_range_t *range, bool keep, const char *tag)
{
    if (!tls && stream < 0 && connect_host())
        return -1;
    char first[11] = "", last[11] = "";
    if (range) {
        ciel_u32(first, range->first);
        ciel_u32(last, range->last);
    }
    const char *parts[] = {opt.head ? "HEAD " : "GET ", path, " HTTP/1.1\r\nHost: ",
                           host, "\r\nUser-Agent: ", agent, "\r\nAccept-Encoding: identity",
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
    if (tls) {
        if (ciel_tls_write(tls, line, used))
            return problem("TLS write failed");
        end = ciel_tls_read(tls, block, sizeof(block));
    } else {
        for (unsigned sent = 0; sent < used;) {
            int n = ciel_stream_transmit(stream, line + sent, used - sent);
            if (n <= 0)
                return problem("HTTP write failed");
            sent += n;
        }
        end = ciel_stream_receive(stream, block, sizeof(block));
    }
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

static int transfer(const ciel_http_range_t *range, unsigned count)
{
    char tag[128] = "";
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
        if (request(agent, range, count > 1, tag))
            return -1;
        if (end <= 0)
            return problem(end == CIEL_ERR_BUSY ? "HTTP connection busy" : "request failed or timed out");
        response_t r = {0};
        int code = headers(&r, range != NULL);
        if (code < 200 || (r.chunked && r.known))
            return problem("invalid or incomplete HTTP response");
        if (opt.follow && *location && (code == 301 || code == 302 || code == 303 ||
                                        code == 307 || code == 308)) {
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
            if (body(false, true, r.length))
                return -1;
            if (!--count)
                return 0;
            if (!r.persistent || pos != end)
                disconnect();
            range++;
            continue;
        }
        if (opt.head || code == 204 || code == 304 || (opt.skip_error_body && code >= 400))
            return 0;
        return body(r.chunked, r.known, r.length);
    }
}

static int fetch(const ciel_http_options_t *options, const ciel_http_range_t *range,
                 unsigned count, const char **error)
{
    if (!options || !options->url || busy) {
        if (error)
            *error = busy ? "HTTP transfer in progress" : "invalid HTTP request";
        return -1;
    }
    busy = true;
    opt = *options;
    failure = NULL;
    int result = transfer(range, count);
    disconnect();
    if (error)
        *error = failure;
    opt = (ciel_http_options_t){0};
    busy = false;
    return result ? -1 : status;
}

int ciel_http_fetch(const ciel_http_options_t *options, const char **error)
{
    return fetch(options, NULL, 0, error);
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
    return fetch(options, ranges, count, error);
}
