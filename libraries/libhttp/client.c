#include <ciel/api.h>
#include <ciel/http.h>
#include <ciel/string.h>
#include <ciel/tls_client.h>
#include <ciel/version.h>

static ciel_http_options_t opt;
static char host[128], path[256], location[384], line[1024];
static char block[CIEL_NET_BLOCK];
static int pos, end, status;
static bool secure, busy, connected;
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
                    ciel_network(CIEL_NET_READ, host, path, block);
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

static int headers(bool *chunked, bool *known, uint64_t *length)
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
            if (!length_value(v, false, &size) || (*known && *length != size))
                return -1;
            *known = true;
            *length = size;
        } else if (matches(line, "transfer-encoding") && strlen(line) == 17) {
            if (!matches(v, "chunked") || v[7])
                return -1;
            *chunked = true;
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
    } else if (connected)
        ciel_tcp_close(0);
    connected = false;
}

static int https_request(const char *agent)
{
    char name[sizeof(host)], endpoint[sizeof(host)];
    ciel_strlcpy(name, host, sizeof(name));
    unsigned n = 0;
    while (name[n] && name[n] != ':')
        n++;
    const char *port = name[n] ? host + n : ":443";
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
    int r = ciel_tls_open(&tls, name, endpoint, opt.ca);
    if (r)
        return problem(ciel_tls_error(r));
    const char *parts[] = {opt.head ? "HEAD " : "GET ", path, " HTTP/1.0\r\nHost: ",
                           host, "\r\nUser-Agent: ", agent, "\r\nConnection: close\r\n\r\n"};
    unsigned used = 0;
    for (unsigned i = 0; i < sizeof(parts) / sizeof(*parts); i++) {
        unsigned size = ciel_strlcpy(line + used, parts[i], sizeof(line) - used);
        if (size >= sizeof(line) - used)
            return problem("request too long");
        used += size;
    }
    if (ciel_tls_write(tls, line, used))
        return problem("TLS write failed");
    end = ciel_tls_read(tls, block, sizeof(block));
    return 0;
}

static int transfer(void)
{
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
        if (secure) {
            if (https_request(agent))
                return 1;
        } else {
            end = ciel_http_request(opt.head ? CIEL_NET_HEAD : CIEL_NET_GET, host, path, agent, block);
            connected = end > 0;
        }
        if (end <= 0)
            return problem(end == CIEL_ERR_BUSY ? "HTTP connection busy" : "request failed or timed out");
        bool chunked = false, known = false;
        uint64_t length = 0;
        int code = headers(&chunked, &known, &length);
        if (code < 200 || (chunked && known))
            return problem("invalid or incomplete HTTP response");
        if (opt.follow && *location && (code == 301 || code == 302 || code == 303 ||
                                        code == 307 || code == 308)) {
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
        if (opt.head || code == 204 || code == 304 || (opt.skip_error_body && code >= 400))
            return 0;
        return body(chunked, known, length);
    }
}

int ciel_http_fetch(const ciel_http_options_t *options, const char **error)
{
    if (!options || !options->url || busy) {
        if (error)
            *error = busy ? "HTTP transfer in progress" : "invalid HTTP request";
        return -1;
    }
    busy = true;
    opt = *options;
    failure = NULL;
    int result = transfer();
    disconnect();
    if (error)
        *error = failure;
    opt = (ciel_http_options_t){0};
    busy = false;
    return result ? -1 : status;
}
