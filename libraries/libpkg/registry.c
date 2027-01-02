#include "internal.h"
#include <ciel/http.h>
#include <stdarg.h>

package_t *available, *installed;
char pkg_error[192], receipts[PATH];
static int lock = -1;

package_t **pkg_available_ptr(void) { return &available; }
package_t **pkg_installed_ptr(void) { return &installed; }
pkg_repo_t **pkg_repositories_ptr(void) { return &repositories; }
char *pkg_error_buf(void) { return pkg_error; }

int fail(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(pkg_error, sizeof(pkg_error), format, args);
    va_end(args);
    return -1;
}

int directory(const char *path)
{
    struct stat st;
    if (lstat(path, &st))
        return ciel_mkdir(path);
    return S_ISDIR(st.st_mode) ? 0 : -1;
}

void encode(char *hex, const uint8_t *bytes, unsigned n)
{
    const char *digits = "0123456789abcdef";
    for (unsigned i = 0; i < n; i++) {
        *hex++ = digits[bytes[i] >> 4];
        *hex++ = digits[bytes[i] & 15];
    }
    *hex = 0;
}

static bool decode(const char *hex, uint8_t *bytes, unsigned n)
{
    if (strlen(hex) != 2 * n)
        return false;
    for (unsigned i = 0; i < 2 * n; i++) {
        int c = tolower(hex[i]);
        if (!isxdigit(c))
            return false;
        int v = isdigit(c) ? c - '0' : c - 'a' + 10;
        bytes[i / 2] = i % 2 ? bytes[i / 2] | v : v << 4;
    }
    return true;
}

static int cache_path(const pkg_repo_t *repo, char index_path[PATH])
{
    /* Keep mirrors and keys separate, including after a global setting changes. */
    char identity[340], name[48] = "index-";
    uint8_t digest[32];
    int n = snprintf(identity, sizeof(identity), "%s %s", repo->url, repo->key);
    if (ciel_sha256(identity, n, digest))
        return fail("Invalid repository configuration");
    encode(name + 6, digest, 16);
    strcat(name, ".idx");
    if (ciel_path(CIEL_APP_CACHE, name, index_path, PATH))
        return fail("Cannot locate package cache");
    return 0;
}

bool valid_id(const char *s)
{
    if (!isalnum(*s) || strlen(s) > 40)
        return false;
    for (; *s; s++)
        if (!islower(*s) && !isdigit(*s) && *s != '-' && *s != '_')
            return false;
    return true;
}

int version_cmp(const char *a, const char *b)
{
    for (int i = 0; i < 3; i++) {
        int diff = atoi(a) - atoi(b);
        if (diff)
            return diff;
        a = strchr(a, '.');
        b = strchr(b, '.');
        a = a ? a + 1 : "";
        b = b ? b + 1 : "";
    }
    return 0;
}

int pkg_compare(package_t *a, package_t *b)
{
    int n = version_cmp(a->version, b->version);
    return n ? n : atoi(a->revision) - atoi(b->revision);
}

static package_t *parse(char *line, const pkg_repo_t *repo)
{
    char *end = strchr(line, '\n');
    if (!end || end[1])
        return NULL;
    *end = 0;
    package_t *p = calloc(1, sizeof(*p) + strlen(line) + 1);
    if (!p)
        return NULL;
    char **fields[] = {&p->id,     &p->version, &p->revision, &p->type, &p->category, &p->system,
                       &p->target, &p->deps,    &p->size,     &p->sha,  &p->summary};
    char *s = strcpy(p->row, line);
    if (repo) {
        p->repo = repo;
        p->origin = repo->id;
        p->signer = repo->key;
    } else if (*s == '@') {
        char *key = strchr(++s, ':');
        char *row = key ? strchr(key + 1, '\t') : NULL;
        if (!row)
            goto bad;
        *key++ = 0;
        *row++ = 0;
        uint8_t bytes[32];
        if (!valid_id(s) || !decode(key, bytes, 32))
            goto bad;
        p->origin = s;
        p->signer = key;
        s = row;
    } else {
        /* Receipts written before multiple repositories belonged to ciel. */
        p->origin = "ciel";
    }
    for (unsigned i = 0; i < sizeof(fields) / sizeof(*fields); i++) {
        if (!s || !*s)
            goto bad;
        *fields[i] = s;
        s = strchr(s, '\t');
        if (s)
            *s++ = 0;
    }
    uint8_t hash[32];
    if (s || !valid_id(p->id) || !valid_id(p->category) || !decode(p->sha, hash, 32) ||
        strlen(p->target) >= 64 || strlen(p->deps) >= 256 ||
        strspn(p->target, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") !=
            strlen(p->target) ||
        (!strcmp(p->type, "library") &&
         (strncmp(p->target, "lib", 3) || !strstr(p->target, ".so."))) ||
        (strcmp(p->type, "app") && strcmp(p->type, "library") && strcmp(p->type, "data") &&
         strcmp(p->type, "meta") && strcmp(p->type, "driver")) ||
        !atoi(p->size) || (unsigned)atoi(p->size) > LIMIT)
        goto bad;
    return p;
bad:
    free(p);
    return NULL;
}

package_t *parse_record(char *line) { return parse(line, NULL); }

int serialize(char out[RECORD], const package_t *p)
{
    int prefix = p->signer ? snprintf(out, RECORD, "@%s:%s\t", p->origin, p->signer) : 0;
    return prefix + snprintf(out + prefix, RECORD - prefix,
                             "%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", p->id, p->version,
                             p->revision, p->type, p->category, p->system, p->target, p->deps,
                             p->size, p->sha, p->summary);
}

bool pkg_same_origin(const package_t *old, const package_t *candidate)
{
    return !strcmp(old->origin, candidate->origin) &&
           (!old->signer || (candidate->signer && !strcmp(old->signer, candidate->signer)));
}

/* Installed dependencies keep their origin. For new dependencies, try the
 * parent's repository before falling back to the regular search order. */
package_t *dependency_candidate(const char *id, const pkg_repo_t *preferred)
{
    package_t *old = pkg_find(installed, id), *first = NULL;
    for (package_t *p = available; p; p = p->next) {
        if (strcmp(p->id, id) || (old && !pkg_same_origin(old, p)))
            continue;
        if (!preferred || p->repo == preferred || old)
            return p;
        if (!first)
            first = p;
    }
    return first;
}

package_t *pkg_candidate(const char *id)
{
    const char *colon = strchr(id, ':');
    if (!colon)
        return dependency_candidate(id, NULL);
    size_t len = colon - id;
    for (package_t *p = available; p; p = p->next)
        if (strlen(p->origin) == len && !strncmp(p->origin, id, len) && !strcmp(p->id, colon + 1))
            return p;
    return NULL;
}

package_t *pkg_find(package_t *list, const char *id)
{
    for (; list; list = list->next)
        if (!strcmp(list->id, id))
            return list;
    return NULL;
}

bool pkg_matches(package_t *p, const char *term)
{
    const char *fields[] = {p->id,
                            p->summary,
                            p->target,
                            p->category,
                            p->type,
                            p->origin,
                            p->repo ? p->repo->name : NULL,
                            NULL};
    if (!term || !*term)
        return true;
    for (int i = 0; fields[i]; i++)
        for (const char *s = fields[i]; *s; s++) {
            unsigned j = 0;
            while (term[j] && tolower(term[j]) == tolower(s[j]))
                j++;
            if (!term[j])
                return true;
        }
    return false;
}

typedef struct {
    int fd;
    unsigned left;
} transfer_t;
static int receive(void *ctx, const void *data, unsigned n)
{
    transfer_t *t = ctx;
    if (n > t->left || ciel_write(t->fd, data, n) != (int)n)
        return -1;
    t->left -= n;
    return 0;
}

int download(const pkg_repo_t *repo, const char *file, unsigned limit)
{
    char path[PATH], url[PATH], name[48];
    snprintf(name, sizeof(name), ".fetch-%d", ciel_getpid());
    if (ciel_path(CIEL_APP_CACHE, name, path, PATH))
        return fail("Cache unavailable");
    transfer_t t = {ciel_open_flags(path, CIEL_O_STAGED | CIEL_O_RDWR), limit};
    if (t.fd < 0)
        return fail("Cannot stage download");
    snprintf(url, PATH, "%s/v1/" CIEL_TARGET "/%s", repo->url, file);
    ciel_http_options_t opt = {.url = url, .body = receive, .context = &t, .skip_error_body = true};
    const char *error = NULL;
    int status = ciel_http_download(&opt, 0, &error);
    if (status != 200 || ciel_seek(t.fd, 0)) {
        ciel_close(t.fd);
        return fail("Download failed (%d) %s", status, error ? error : file);
    }
    return t.fd;
}

static int hash_stream(int fd, uint8_t out[32], unsigned bound, bool exact)
{
    ciel_hash_t ctx;
    char buf[2048];
    if (ciel_hash_init(&ctx, 256))
        return -1;
    int n;
    while ((n = ciel_read(fd, buf, sizeof(buf))) > 0) {
        if ((unsigned)n > bound || ciel_hash_update(&ctx, buf, n))
            return -1;
        bound -= n;
    }
    return n || (exact && bound) || ciel_hash_finish(&ctx, out, 32) ? -1 : 0;
}

int checksum(int fd, char hex[65], unsigned size)
{
    uint8_t hash[32];
    if (ciel_seek(fd, 0) || hash_stream(fd, hash, size, true))
        return -1;
    encode(hex, hash, 32);
    return 0;
}

static void clear(package_t **list)
{
    while (*list) {
        package_t *next = (*list)->next;
        free(*list);
        *list = next;
    }
}

static int validate(int fd, const pkg_repo_t *repo, package_t **result)
{
    char header[129], line[ROW];
    uint8_t sig[64], hash[32], public_key[32];
    if (ciel_read(fd, header, 129) != 129 || header[128] != '\n')
        return fail("Bad index header");
    header[128] = 0;
    if (!decode(repo->key, public_key, 32) || !decode(header, sig, 64) ||
        hash_stream(fd, hash, 512 * 1024 - 129, false) ||
        ciel_ed25519_verify(public_key, hash, 32, sig) || ciel_seek(fd, 129) != 129)
        return fail("Invalid repository signature");
    int copy = dup(fd);
    FILE *f = copy < 0 ? NULL : fdopen(copy, "r");
    if (!f) {
        if (copy >= 0)
            ciel_close(copy);
        return fail("Cannot read index");
    }
    bool ok = fgets(line, ROW, f) && !strcmp(line, "ciel-1\t" CIEL_TARGET "\n");
    package_t *items = NULL, *last = NULL;
    while (ok && fgets(line, ROW, f)) {
        package_t *p = parse(line, repo);
        if (!p || (last && strcmp(last->id, p->id) >= 0)) {
            free(p);
            ok = false;
            break;
        }
        if (last)
            last->next = p;
        else
            items = p;
        last = p;
    }
    ok = ok && !ferror(f);
    fclose(f);
    if (!ok) {
        clear(&items);
        return fail("Invalid or incompatible index");
    }
    *result = items;
    return 0;
}

static int refresh(const pkg_repo_t *repo)
{
    char path[PATH];
    if (cache_path(repo, path))
        return -1;
    int fd = download(repo, "index.idx", 512 * 1024);
    if (fd < 0)
        return -1;
    package_t *items = NULL;
    int rc = validate(fd, repo, &items);
    clear(&items);
    if (!rc) {
        int old = ciel_open(path);
        rc = ciel_publish_file(path, old < 0 ? -1 : old, fd);
        if (old >= 0)
            ciel_close(old);
        if (rc)
            fail("Cannot publish cache (%d)", rc);
    }
    if (rc)
        ciel_close(fd);
    return rc;
}

int pkg_update(const char *id)
{
    if (pkg_repos(false))
        return -1;
    int updated = 0, failures = 0;
    char first[155] = "";
    for (pkg_repo_t *r = repositories; r; r = r->next) {
        if (r->disabled || (id && strcmp(r->id, id)))
            continue;
        if (refresh(r)) {
            if (!failures++)
                snprintf(first, sizeof(first), "%s: %s", r->id, pkg_error);
        } else
            updated++;
    }
    if (failures)
        return fail("%s (%d updated, %d failed)", first, updated, failures);
    if (!updated)
        return fail("No enabled repository matches %s", id ? id : "this profile");
    return 0;
}

/* Never let a missing or damaged cache suppress other verified catalogs. */
static int load_indexes(void)
{
    if (pkg_repos(false))
        return -1;
    package_t **tail = &available;
    bool loaded = false;
    for (pkg_repo_t *r = repositories; r; r = r->next) {
        char path[PATH];
        if (r->disabled || cache_path(r, path))
            continue;
        int fd = ciel_open(path);
        if (fd < 0)
            continue;
        int rc = validate(fd, r, tail);
        ciel_close(fd);
        if (rc)
            continue;
        loaded = true;
        while (*tail)
            tail = &(*tail)->next;
    }
    if (!loaded)
        return *pkg_error ? -1 : fail("Run pkg update first");
    return 0;
}

void clear_catalog(void)
{
    clear(&available);
    while (repositories) {
        pkg_repo_t *next = repositories->next;
        free(repositories);
        repositories = next;
    }
}

void pkg_close(void)
{
    clear_catalog();
    clear(&installed);
    pkg_unlock();
}

void pkg_unlock(void)
{
    if (lock >= 0)
        ciel_close(lock);
    lock = -1;
}

int pkg_load(bool offline)
{
    pkg_close();
    pkg_error[0] = 0;
    char path[PATH], line[RECORD + 1];
    if (ciel_path(CIEL_APP_DATA, "installed", receipts, PATH) || directory(receipts) ||
        ciel_path(CIEL_APP_DATA, "lock", path, PATH))
        return fail("Cannot open package database");
    lock = open(path, O_RDWR | O_CREAT, 0600);
    struct flock exclusive = {.l_type = F_WRLCK};
    if (lock < 0 || fcntl(lock, F_SETLK, &exclusive))
        return fail("Package database busy");
    int dir = ciel_opendir(receipts);
    if (dir < 0)
        return fail("Cannot read installed packages");
    ciel_dirent_t e;
    int rc;
    while ((rc = ciel_readdir(dir, &e)) == 1) {
        if (!valid_id(e.name) || ciel_path_join(receipts, e.name, path, PATH))
            continue;
        FILE *f = fopen(path, "r");
        package_t *p = f && fgets(line, sizeof(line), f) ? parse_record(line + 1) : NULL;
        if (f)
            fclose(f);
        if (!p || strcmp(p->id, e.name)) {
            free(p);
            rc = -1;
            break;
        }
        p->automatic = *line == 'A';
        p->next = installed;
        installed = p;
    }
    ciel_close(dir);
    if (rc)
        return fail("Damaged package database");
    if (recover())
        return -1;
    return offline ? 0 : load_indexes();
}
