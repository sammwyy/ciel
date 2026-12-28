#include <ciel/http.h>
#include <errno.h>
#include <sys/stat.h>
#include "../cli.h"

/* One invocation owns one connection. Only headers and a single read block
 * are buffered; the body goes directly to a file, pipe or terminal. */
static struct {
    bool wget, head, include, verbose, follow, fail, silent, show_error, remote;
    const char *name, *url, *output, *ca, *resolve;
    int redirects;
    bool ranged, compressed;
    ciel_http_range_t range;
} opt;
static char path[256];
static bool progress_shown;
static unsigned progress_bytes, mib;
static const char *write_error;

static int problem(const char *message)
{
    if (progress_shown)
        text(2, "\n");
    if (!opt.silent || opt.show_error)
        error(opt.name, message);
    return 1;
}

static bool parse_range(const char *s)
{
    unsigned ends[2] = {0};
    for (int i = 0; i < 2; i++) {
        if (*s < '0' || *s > '9')
            return false;
        do {
            unsigned digit = *s++ - '0';
            if (ends[i] > (UINT32_MAX - digit) / 10)
                return false;
            ends[i] = ends[i] * 10 + digit;
        } while (*s >= '0' && *s <= '9');
        if (!i && *s++ != '-')
            return false;
    }
    if (*s || ends[0] > ends[1])
        return false;
    opt.range = (ciel_http_range_t){ends[0], ends[1]};
    opt.ranged = true;
    return true;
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
            strlcpy(path, argv[2], sizeof(path));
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
            if (eq(p, "--compressed")) {
                opt.compressed = true;
                continue;
            }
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
            else if (!opt.wget && eq(p, "--range")) p = "-r";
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
            if (!opt.wget && *p == 'r') {
                const char *value = p[1] ? p + 1 : ++i < argc ? argv[i] : NULL;
                if (!value || opt.ranged || !parse_range(value))
                    return false;
                break;
            }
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
    return opt.url && (!opt.output || *opt.output) && !((opt.head || opt.compressed) && opt.ranged);
}

static void request(void *ctx, bool https, const char *host, const char *target)
{
    (void)ctx;
    text(2, opt.head ? "HEAD " : "GET ");
    text(2, https ? "https://" : "http://");
    text(2, host);
    text(2, target);
    text(2, "\n");
}

static int header(void *ctx, const char *line)
{
    int fd = *(int *)ctx;
    if (opt.verbose && (!text(2, line) || !text(2, "\n")))
        return -1;
    return opt.include && (!text(fd, line) || !text(fd, "\r\n"));
}

static int receive(void *ctx, const void *data, unsigned n)
{
    int fd = *(int *)ctx;
    const char *p = data;
    while (n) {
        int sent = write(fd, p, n);
        if (sent <= 0) {
            write_error = sent < 0 && errno == ENOMEM ?
                "Out of memory. For large files use a disk-backed home, not Live RAM or /tmp." :
                sent ? strerror(errno) : "write failed";
            return -1;
        }
        p += sent;
        n -= sent;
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
    return 0;
}

static int transfer(int fd, const char *url)
{
    ciel_http_options_t options = {
        .url = url, .ca = opt.ca, .resolve = opt.resolve,
        .agent = opt.wget ? "wget/" CIEL_VERSION " (Ciel)" :
                 eq(opt.name, "curl") ? "curl/" CIEL_VERSION " (Ciel)" :
                 "httpget/" CIEL_VERSION " (Ciel)",
        .head = opt.head, .follow = opt.follow, .redirects = opt.redirects,
        .skip_error_body = opt.fail, .context = &fd, .body = receive,
        .header = opt.verbose || opt.include ? header : NULL,
        .request = (opt.wget && !opt.silent) || opt.verbose ? request : NULL
    };
    const char *failure;
    int code = opt.ranged ? ciel_http_ranges(&options, &opt.range, 1, &failure) :
                            ciel_http_download(&options, opt.compressed ? 64u * 1024 * 1024 : 0, &failure);
    if (code < 0)
        return problem(write_error ? write_error : failure);
    if (opt.fail && code >= 400) {
        char message[20] = "HTTP ";
        ciel_u32(message + 5, code);
        return problem(message);
    }
    return 0;
}

int http(int argc, char **argv)
{
    if (!options(argc, argv))
        return 2;
    char url[400];
    const char *scheme = strstr(opt.url, "://");
    unsigned prefix_size = scheme ? 0 : 7;
    if (strlen(opt.url) + prefix_size + strlen(path) >= sizeof(url))
        return problem("URL too long");
    memcpy(url, "http://", prefix_size);
    strlcpy(url + prefix_size, opt.url, sizeof(url) - prefix_size);
    const char *authority = strstr(url, "://") + 3;
    const char *target = authority;
    while (*target && *target != '/' && *target != '?' && *target != '#')
        target++;
    if (!*target && *path)
        strlcpy(url + strlen(url), path, sizeof(url) - strlen(url));
    char filename[CIEL_NAME_MAX], stage[CIEL_PATH_MAX];
    if (opt.remote && !opt.output && !(opt.wget && opt.head)) {
        const char *base = target, *p = target;
        for (; *p && *p != '?' && *p != '#'; p++)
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
        struct stat e;
        if (!stat(opt.output, &e))
            return problem("output already exists");
        unsigned prefix = leaf(opt.output) - opt.output;
        if (prefix + 21 >= sizeof(stage))
            return problem("output path too long");
        memcpy(stage, opt.output, prefix);
        memcpy(stage + prefix, ".download-", 10);
        ciel_u32(stage + prefix + 10, getpid());
        fd = ciel_open_flags(stage, CIEL_O_WRONLY | CIEL_O_STAGED);
        if (fd < 0)
            return problem(ciel_strerror(fd));
    }
    int status = transfer(fd, url);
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
        if (close(fd) && !status)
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
