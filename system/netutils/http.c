#include "../cli.h"
#include <ciel/tls_client.h>

/* One invocation owns one connection. Only headers and a single read block
 * are buffered; the body goes directly to a file, pipe or terminal. */
static struct {
    bool wget, head, include, verbose, follow, fail, silent, show_error, remote;
    const char *name, *url, *output, *ca, *resolve;
    int redirects;
} opt;
static char host[128], path[256], location[384], line[1024];
static char block[CIEL_NET_BLOCK];
static int pos, end;
static bool progress_shown;
static bool secure;
static ciel_tls_t *tls;

static int problem(const char *message)
{
    if (progress_shown)
        text(2, "\n");
    if (!opt.silent || opt.show_error)
        error(opt.name, message);
    return 1;
}

static bool options(int argc, char **argv)
{
    opt.name = argv[0];
    opt.wget = eq(opt.name, "wget");
    opt.follow = opt.fail = opt.remote = opt.wget;
    opt.redirects = 10;
    if (eq(opt.name, "httpget")) {
        opt.include = true;
        if (argc != 2 && argc != 3)
            return false;
        opt.url = argv[1];
        if (argc == 3) {
            if (*argv[2] != '/' || strlen(argv[2]) >= sizeof(path))
                return false;
            ciel_strlcpy(path, argv[2], sizeof(path));
        }
        return true;
    }
    bool literal = false;
    for (int i = 1; i < argc; i++) {
        const char *p = argv[i];
        if (*p != '-' || literal) {
            if (opt.url)
                return false;
            opt.url = p;
            continue;
        }
        if (eq(p, "--")) {
            literal = true;
            continue;
        }
        if (p[1] == '-') {
            if (eq(p, "--cacert") || eq(p, "--ca-certificate") || eq(p, "--resolve")) {
                if (++i == argc || !*argv[i])
                    return false;
                if (eq(p, "--resolve"))
                    opt.resolve = argv[i];
                else
                    opt.ca = argv[i];
                continue;
            }
            if (opt.wget && eq(p, "--spider")) {
                opt.head = true;
                continue;
            }
            if (opt.wget && !strncmp(p, "--max-redirect=", 15)) {
                opt.redirects = decimal(p + 15);
                if (opt.redirects < 0)
                    return false;
                continue;
            }
            const char *output = opt.wget ? "--output-document" : "--output";
            unsigned n = strlen(output);
            if (!strncmp(p, output, n) && p[n] == '=') {
                opt.output = p + n + 1;
                continue;
            }
            if (eq(p, output)) p = opt.wget ? "-O" : "-o";
            else if (opt.wget && eq(p, "--quiet")) p = "-q";
            else if (opt.wget && eq(p, "--server-response")) p = "-S";
            else if (opt.wget) return false;
            else if (eq(p, "--remote-name")) p = "-O";
            else if (eq(p, "--silent")) p = "-s";
            else if (eq(p, "--show-error")) p = "-S";
            else if (eq(p, "--include")) p = "-i";
            else if (eq(p, "--head")) p = "-I";
            else if (eq(p, "--verbose")) p = "-v";
            else if (eq(p, "--location")) p = "-L";
            else if (eq(p, "--fail")) p = "-f";
            else return false;
        }
        if (!*++p)
            return false;
        for (; *p; p++) {
            if (*p == (opt.wget ? 'O' : 'o')) {
                opt.output = p[1] ? p + 1 : ++i < argc ? argv[i] : NULL;
                if (!opt.output)
                    return false;
                break;
            }
            if (*p == (opt.wget ? 'q' : 's')) opt.silent = true;
            else if (*p == 'S' && opt.wget) opt.verbose = true;
            else if (opt.wget) return false;
            else if (*p == 'S') opt.show_error = true;
            else if (*p == 'O') opt.remote = true;
            else if (*p == 'I') opt.head = opt.include = true;
            else if (*p == 'i') opt.include = true;
            else if (*p == 'v') opt.verbose = true;
            else if (*p == 'L') opt.follow = true;
            else if (*p == 'f') opt.fail = true;
            else return false;
        }
    }
    return opt.url && (!opt.output || *opt.output);
}

static bool matches(const char *s, const char *key);

static bool parse_url(const char *url, bool redirect)
{
    bool https = matches(url, "https://");
    bool absolute = https || matches(url, "http://");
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
        if (!redirect && !*url && *path)
            return true;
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

static int headers(int fd, bool *chunked, bool *known, uint64_t *length)
{
    int code = 0;
    location[0] = 0;
    for (;;) {
        int n = read_line();
        if (n < 0)
            return -1;
        if (opt.verbose && (!text(2, line) || !text(2, "\n")))
            return -1;
        if (opt.include && (!text(fd, line) || !text(fd, "\r\n")))
            return -1;
        if (!n)
            return code;
        if (!code) {
            if (n < 12 || (strncmp(line, "HTTP/1.0 ", 9) && strncmp(line, "HTTP/1.1 ", 9)))
                return -1;
            line[12] = 0;
            code = decimal(line + 9);
            if (code < 100)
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

static int body(int fd, bool chunked, bool known, uint64_t left)
{
    unsigned progress_bytes = 0, mib = 0;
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
            while (n) {
                int sent = ciel_write(fd, block + pos, n);
                if (sent <= 0)
                    return problem(sent == CIEL_ERR_NO_MEMORY ?
                        "Out of memory. For large files use a disk-backed home, not Live RAM or /tmp." :
                        sent ? ciel_strerror(sent) : "write failed");
                pos += sent;
                n -= sent;
                if (known || chunked)
                    left -= sent;
                progress_bytes += sent;
                if (fd != 1 && opt.wget && !opt.silent && progress_bytes >= (1u << 20)) {
                    char progress[12];
                    progress_bytes -= 1u << 20;
                    progress_shown = true;
                    ciel_u32(progress, ++mib);
                    text(2, "\rReceived ");
                    text(2, progress);
                    text(2, " MiB");
                }
            }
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
    } else
        ciel_network(CIEL_NET_CLOSE, host, path, block);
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

static int transfer(int fd)
{
    const char *agent = opt.wget ? "wget/" CIEL_VERSION " (Ciel)" :
                        eq(opt.name, "curl") ? "curl/" CIEL_VERSION " (Ciel)" :
                        "httpget/" CIEL_VERSION " (Ciel)";
    for (;;) {
        if ((opt.wget && !opt.silent) || opt.verbose) {
            text(2, opt.head ? "HEAD " : "GET ");
            text(2, secure ? "https://" : "http://");
            text(2, host);
            text(2, path);
            text(2, "\n");
        }
        pos = 0;
        if (secure) {
            if (https_request(agent))
                return 1;
        } else
            end = ciel_http_request(opt.head ? CIEL_NET_HEAD : CIEL_NET_GET, host, path, agent, block);
        if (end <= 0)
            return problem(end == CIEL_ERR_BUSY ? "HTTP connection busy" : "request failed or timed out");
        bool chunked = false, known = false;
        uint64_t length = 0;
        int code = headers(fd, &chunked, &known, &length);
        if (code < 200 || (chunked && known))
            return problem("invalid or incomplete HTTP response");
        if (opt.follow && *location && (code == 301 || code == 302 || code == 303 ||
                                        code == 307 || code == 308)) {
            if (!opt.redirects--)
                return problem("too many redirects");
            disconnect();
            if (secure && matches(location, "http://"))
                return problem("refusing HTTPS downgrade");
            if (!parse_url(location, true))
                return problem("invalid redirect");
            continue;
        }
        if (opt.fail && code >= 400) {
            char message[20] = "HTTP ";
            ciel_u32(message + 5, code);
            return problem(message);
        }
        if (opt.head || code == 204 || code == 304)
            return 0;
        return body(fd, chunked, known, length);
    }
}

int http(int argc, char **argv)
{
    if (!options(argc, argv))
        return 2;
    if (!parse_url(opt.url, false))
        return problem("expected http:// or https://HOST[:PORT]/PATH");
    char filename[CIEL_NAME_MAX], stage[CIEL_PATH_MAX];
    if (opt.remote && !opt.output && !(opt.wget && opt.head)) {
        const char *base = path, *p = path;
        for (; *p && *p != '?'; p++)
            if (*p == '/')
                base = p + 1;
        if ((unsigned)(p - base) >= sizeof(filename))
            return problem("name too long; specify an output file");
        memcpy(filename, base, p - base);
        filename[p - base] = 0;
        opt.output = *filename ? filename : "index.html";
    }
    bool file = opt.output && !eq(opt.output, "-") && !(opt.wget && opt.head);
    int fd = 1;
    if (file) {
        ciel_dirent_t e;
        if (ciel_stat(opt.output, &e) == 1)
            return problem("output already exists");
        unsigned prefix = leaf(opt.output) - opt.output;
        if (prefix + 21 >= sizeof(stage))
            return problem("output path too long");
        memcpy(stage, opt.output, prefix);
        memcpy(stage + prefix, ".download-", 10);
        ciel_u32(stage + prefix + 10, ciel_getpid());
        fd = ciel_open_flags(stage, CIEL_O_WRONLY | CIEL_O_STAGED);
        if (fd < 0)
            return problem(ciel_strerror(fd));
    }
    int status = transfer(fd);
    disconnect();
    if (file) {
        if (!status) {
            int r = ciel_ioctl(fd, CIEL_IOCTL_FILE_SYNC, 0);
            if (!r)
                r = ciel_rename(stage, opt.output);
            if (r)
                status = problem(ciel_strerror(r));
            else if (ciel_ioctl(fd, CIEL_IOCTL_FILE_SYNC, 0))
                status = problem("File published but final disk flush failed");
        }
        if (ciel_close(fd) && !status)
            status = problem("close failed");
        if (!status && opt.wget && !opt.silent) {
            if (progress_shown)
                text(2, "\n");
            text(2, "Saved ");
            text(2, opt.output);
            text(2, "\n");
        }
    }
    return status;
}
