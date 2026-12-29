#include "internal.h"
#include <ciel/version.h>
#include <errno.h>
#include <tar.h>

typedef struct {
    char final[PATH], stage[PATH], old[PATH], receipt[PATH], journal[PATH];
} paths_t;

static int paths(paths_t *t, const package_t *p)
{
    char root[PATH], name[80];
    unsigned kind = CIEL_PATH_USER_APPS;
    const char *relative = NULL;
    snprintf(name, sizeof(name), "%s.app", p->id);
    if (!strcmp(p->type, "library")) {
        kind = CIEL_PATH_HOME;
        relative = ".lib";
        strcpy(name, p->target);
    } else if (strcmp(p->type, "app")) {
        kind = CIEL_PATH_USER_DATA;
        relative = "packages";
        strcpy(name, p->id);
    }
    if (ciel_path(kind, relative, root, PATH) || directory(root) ||
        ciel_path_join(root, name, t->final, PATH) ||
        ciel_path_join(receipts, p->id, t->receipt, PATH) ||
        ciel_path(CIEL_APP_DATA, "transaction", t->journal, PATH))
        return -1;
    snprintf(name, sizeof(name), ".pkg-%s-new", p->id);
    if (ciel_path_join(root, name, t->stage, PATH))
        return -1;
    snprintf(name, sizeof(name), ".pkg-%s-old", p->id);
    return ciel_path_join(root, name, t->old, PATH);
}

static bool exists(const char *path)
{
    struct stat st;
    return !lstat(path, &st) || errno != ENOENT;
}

/* Only walk a detached package tree. A link is always a leaf. */
static int discard(const char *path, unsigned depth)
{
    struct stat st;
    if (lstat(path, &st))
        return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode))
        return unlink(path);
    if (depth > 12)
        return -1;
    for (;;) {
        int fd = ciel_opendir(path);
        if (fd < 0)
            return -1;
        ciel_dirent_t e;
        int n = ciel_readdir(fd, &e);
        ciel_close(fd);
        if (!n)
            return rmdir(path);
        char child[PATH];
        if (n < 0 || !strcmp(e.name, ".") || !strcmp(e.name, "..") ||
            ciel_path_join(path, e.name, child, PATH) || discard(child, depth + 1))
            return -1;
    }
}

/* The receipt is the commit point. Before it, restore the previous name.
 * After it, only detached files remain to be cleaned up. */
int recover(void)
{
    paths_t t;
    char line[RECORD + 1];
    if (ciel_path(CIEL_APP_DATA, "transaction", t.journal, PATH))
        return fail("No journal path");
    FILE *f = fopen(t.journal, "r");
    if (!f)
        return errno == ENOENT ? 0 : fail("Cannot read package journal");
    package_t *p = fgets(line, sizeof(line), f) ? parse_record(line + 1) : NULL;
    fclose(f);
    if (!p || paths(&t, p)) {
        free(p);
        return fail("Corrupt transaction");
    }
    package_t *current = pkg_find(installed, p->id);
    bool committed = *line == 'R' ? !current : current && !strcmp(current->sha, p->sha);
    int rc = 0;
    if (committed)
        rc = discard(t.old, 0);
    else if (exists(t.old)) {
        if (exists(t.final))
            rc = ciel_rename(t.final, t.stage);
        if (!rc)
            rc = ciel_rename(t.old, t.final);
    } else if (*line == 'I' && !exists(t.stage) && exists(t.final))
        rc = ciel_rename(t.final, t.stage);
    if (!rc)
        rc = discard(t.stage, 0);
    if (!rc && !strcmp(p->type, "app"))
        rc = ciel_app_refresh();
    free(p);
    return rc || ciel_sync() || unlink(t.journal) || ciel_sync() ? fail("Package recovery pending")
                                                                 : 0;
}

typedef struct {
    const char *stage, *soname;
    int out, record;
    unsigned entries, size;
    char member[PATH];
    ciel_hash_t hash;
} unpack_t;

static int finish_file(unpack_t *u)
{
    if (u->out < 0)
        return 0;
    int fd = u->out;
    u->out = -1;
    uint8_t hash[32];
    char text[ROW], hex[65];
    if (ciel_close(fd) || ciel_hash_finish(&u->hash, hash, 32))
        return -1;
    encode(hex, hash, 32);
    int n = snprintf(text, ROW, "%s %u %s\n", hex, u->size, u->member);
    return ciel_write(u->record, text, n) == n ? 0 : -1;
}

static int entry(void *ctx, const char *path, uint32_t size, int dir)
{
    unpack_t *u = ctx;
    if (finish_file(u) || dir)
        return -1;
    if (!u->entries++)
        return strcmp(path, "package.json") || size > 4096;
    if (strncmp(path, "payload/", 8) || strlen(path + 8) > 210)
        return -1;
    path += 8;
    char dest[PATH];
    if (u->soname) {
        if (strcmp(path, u->soname) || u->entries != 2)
            return -1;
        strcpy(dest, u->stage);
    } else {
        if (ciel_path_join(u->stage, path, dest, PATH))
            return -1;
        unsigned depth = 0;
        for (char *s = dest + strlen(u->stage) + 1; *s; s++)
            if (*s == '/') {
                *s = 0;
                if (++depth >= 12 || directory(dest))
                    return -1;
                *s = '/';
            }
    }
    strcpy(u->member, path);
    u->size = size;
    u->out = ciel_open_flags(dest, CIEL_O_WRONLY | CIEL_O_CREAT | CIEL_O_EXCL);
    return u->out < 0 || ciel_hash_init(&u->hash, 256);
}

static int block(void *ctx, const void *data, unsigned n)
{
    unpack_t *u = ctx;
    if (u->entries == 1)
        return 0;
    return ciel_write(u->out, data, n) != (int)n || ciel_hash_update(&u->hash, data, n);
}

static int unpack(const paths_t *t, const package_t *p, int fd, int record)
{
    unpack_t u = {.stage = t->stage, .out = -1, .record = record};
    if (!strcmp(p->type, "library"))
        u.soname = p->target;
    else if (ciel_mkdir(t->stage))
        return -1;
    archive_sink_t sink = {&u, entry, block};
    int rc = tar_read_gzip(fd, 1024, LIMIT, sink);
    if (finish_file(&u) || rc || !u.entries || (u.entries == 1 && strcmp(p->type, "meta")))
        return -1;
    return 0;
}

/* Refuse to remove a tree containing extra user files or links. */
static int file_count(const char *path, unsigned depth)
{
    struct stat st;
    if (depth > 12 || lstat(path, &st))
        return -1;
    if (S_ISREG(st.st_mode))
        return 1;
    if (!S_ISDIR(st.st_mode))
        return -1;
    int fd = ciel_opendir(path);
    if (fd < 0)
        return -1;
    ciel_dirent_t e;
    int total = 0, rc;
    while ((rc = ciel_readdir(fd, &e)) == 1) {
        char child[PATH];
        int n = ciel_path_join(path, e.name, child, PATH) ? -1 : file_count(child, depth + 1);
        if (n < 0 || total + n > 1024) {
            rc = -1;
            break;
        }
        total += n;
    }
    ciel_close(fd);
    return rc ? -1 : total;
}

static int verify(package_t *p)
{
    paths_t t;
    if (paths(&t, p) || !exists(t.final))
        return fail("Missing %s", p->id);
    FILE *f = fopen(t.receipt, "r");
    char line[RECORD + 1];
    int remaining = file_count(t.final, 0);
    bool ok = remaining >= 0 && f && fgets(line, sizeof(line), f);
    while (ok && fgets(line, sizeof(line), f)) {
        char path[PATH], hash[65];
        if (--remaining < 0 || strlen(line) < 69 || line[64] != ' ') {
            ok = false;
            break;
        }
        line[64] = 0;
        char *name = strchr(line + 65, ' ');
        if (!name) {
            ok = false;
            break;
        }
        *name++ = 0;
        name[strcspn(name, "\n")] = 0;
        if (!strcmp(p->type, "library"))
            strcpy(path, t.final);
        else if (ciel_path_join(t.final, name, path, PATH)) {
            ok = false;
            break;
        }
        int fd = ciel_open(path);
        ok = fd >= 0 && !checksum(fd, hash, atoi(line + 65)) && !strcmp(hash, line);
        if (fd >= 0)
            ciel_close(fd);
    }
    ok = ok && !remaining && !ferror(f);
    if (f)
        fclose(f);
    return ok ? 0 : fail("Modified or missing files in %s", p->id);
}

int pkg_verify(const char *id)
{
    if (id && !pkg_find(installed, id))
        return fail("Not installed");
    for (package_t *p = installed; p; p = p->next)
        if ((!id || !strcmp(id, p->id)) && verify(p))
            return -1;
    return 0;
}

static int change(package_t *p, int archive, bool remove, bool automatic)
{
    paths_t t;
    package_t *old = pkg_find(installed, p->id);
    if (paths(&t, p) || exists(t.stage) || exists(t.old) || (!old && exists(t.final)))
        return fail("%s has a path conflict", p->id);
    if (old && (strcmp(old->type, p->type) || strcmp(old->target, p->target) || verify(old)))
        return fail("%s changed, refusing replacement", p->id);
    ciel_app_info_t info;
    bool app = !strcmp(p->type, "app");
    if (app && !old && !ciel_app_info(p->target, &info))
        return fail("App ID already installed");
    char line[RECORD + 1], tmp[PATH];
    int n = 1 + serialize(line + 1, p);
    line[0] = remove ? 'R' : old ? 'U' : 'I';
    int record = -1, expected = -1;
    package_t *copy = NULL;
    if (!remove) {
        /* Record extraction before creating the stage. If killed here,
         * recovery discards the partial tree and leaves the live name alone. */
        if (ciel_path_join(receipts, ".pending", tmp, PATH))
            return fail("Bad receipt path");
        record = ciel_open_flags(tmp, CIEL_O_STAGED | CIEL_O_RDWR);
        if (record < 0)
            return fail("Cannot write package receipt");
        char op = line[0];
        line[0] = 'S';
        if (ciel_replace_file(t.journal, -1, line, n)) {
            ciel_close(record);
            return fail("Cannot start extraction");
        }
        line[0] = automatic ? 'A' : 'M';
        int written = ciel_write(record, line, n);
        line[0] = op;
        if (written != n || unpack(&t, p, archive, record)) {
            ciel_close(record);
            if (recover())
                return -1;
            return fail("Cannot unpack %s, check storage", p->id);
        }
    }
    int start = remove ? -1 : ciel_open(t.journal);
    int rc = ciel_replace_file(t.journal, start < 0 ? -1 : start, line, n);
    if (start >= 0)
        ciel_close(start);
    if (rc) {
        if (record >= 0)
            ciel_close(record);
        discard(t.stage, 0);
        return fail("Cannot start transaction");
    }
    if (!remove) {
        copy = parse_record(line + 1);
        if (copy)
            copy->automatic = automatic;
        else
            rc = -1;
    }
    if (!rc && old)
        rc = ciel_rename(t.final, t.old);
    if (!rc && !remove)
        rc = ciel_rename(t.stage, t.final);
    if (!rc && app) {
        rc = ciel_app_refresh();
        if (!rc && !remove &&
            (ciel_app_info(t.final, &info) || !info.personal || strcmp(info.id, p->target) ||
             strcmp(info.version, p->version)))
            rc = -1;
    }
    if (!rc && ciel_sync())
        rc = -1;
    if (!rc && remove)
        rc = unlink(t.receipt);
    else if (!rc) {
        if (old)
            expected = ciel_open(t.receipt);
        rc = ciel_publish_file(t.receipt, expected, record);
        if (expected >= 0)
            ciel_close(expected);
        if (!rc)
            record = -1;
    }
    if (record >= 0)
        ciel_close(record);
    if (!rc) {
        package_t **slot = &installed;
        while (*slot && *slot != old)
            slot = &(*slot)->next;
        *slot = old ? old->next : NULL;
        free(old);
        if (copy) {
            copy->next = installed;
            installed = copy;
        }
    } else
        free(copy);
    if (recover())
        return -1;
    return rc ? fail("Cannot change package (%d), close running apps", rc) : 0;
}

static char *dependency(char **cursor, char **minimum)
{
    char *name = *cursor;
    if (!name || !strcmp(name, "-"))
        return NULL;
    *cursor = strchr(name, ',');
    if (*cursor)
        *(*cursor)++ = 0;
    *minimum = strstr(name, ">=");
    if (*minimum) {
        **minimum = 0;
        *minimum += 2;
    }
    return name;
}

static int plan(package_t *p, unsigned depth, package_t **order, unsigned *count)
{
    if (p->planned)
        return 0;
    if (depth >= 32 || p->visiting)
        return fail("Dependency cycle at %s", p->id);
    if (!strcmp(p->type, "driver"))
        return fail("Drivers require a verified system image");
    if (version_cmp(p->system, CIEL_VERSION) > 0)
        return fail("Requires Ciel %s", p->system);
    package_t *old = pkg_find(installed, p->id);
    if (old && !pkg_same_origin(old, p))
        return fail("%s is pinned to its original repository and key (%s)", p->id, old->origin);
    if (old && pkg_compare(old, p) > 0)
        return fail("Refusing downgrade of %s", p->id);
    p->visiting = true;
    char deps[256], *next = strcpy(deps, p->deps), *min, *name;
    while ((name = dependency(&next, &min))) {
        package_t *dep = dependency_candidate(name, p->repo);
        if (!dep) {
            package_t *existing = pkg_find(installed, name);
            if (existing && strcmp(existing->type, "app") && strcmp(existing->type, "driver") &&
                (!min || version_cmp(existing->version, min) >= 0))
                continue;
        }
        if (!dep || !strcmp(dep->type, "app") || (min && version_cmp(dep->version, min) < 0))
            return fail("Unsatisfied dependency %s", name);
        if (plan(dep, depth + 1, order, count))
            return -1;
    }
    p->visiting = false;
    for (unsigned i = 0; i < *count; i++)
        if (!strcmp(order[i]->id, p->id))
            return fail("Conflicting repositories for %s", p->id);
    p->planned = true;
    if (*count == 128)
        return fail("Too many dependencies");
    order[(*count)++] = p;
    return 0;
}

static int install(const char *id, bool manual)
{
    int local = -1;
    package_t *root = NULL;
    if (strchr(id, '/')) {
        local = open(id, O_RDONLY);
        struct stat st;
        char hash[65];
        if (local >= 0 && !fstat(local, &st) && st.st_size > 0 && st.st_size <= LIMIT &&
            !checksum(local, hash, st.st_size))
            for (package_t *p = available; p; p = p->next)
                if (!strcmp(hash, p->sha)) {
                    package_t *old = pkg_find(installed, p->id);
                    if (old && !pkg_same_origin(old, p))
                        continue;
                    root = p;
                    break;
                }
    } else
        root = pkg_candidate(id);
    for (package_t *p = available; p; p = p->next)
        p->planned = p->visiting = false;
    package_t *order[128];
    unsigned count = 0;
    int rc = root ? plan(root, 0, order, &count) : fail("Package not in trusted index");
    for (unsigned i = 0; !rc && i < count; i++) {
        package_t *p = order[i], *old = pkg_find(installed, p->id);
        if (old && !strcmp(old->sha, p->sha)) {
            if (manual && p == root && old->automatic) {
                paths_t t;
                int fd = paths(&t, p) ? -1 : open(t.receipt, O_WRONLY);
                if (fd < 0 || write(fd, "M", 1) != 1)
                    rc = fail("Cannot mark manual");
                else
                    old->automatic = false;
                if (fd >= 0)
                    close(fd);
            }
            continue;
        }
        char file[96], hash[65];
        snprintf(file, sizeof(file), "packages/%s.cpkg", p->sha);
        int fd = p == root && local >= 0 ? local : download(p->repo, file, atoi(p->size));
        if (fd < 0)
            rc = -1;
        else if (checksum(fd, hash, atoi(p->size)) || strcmp(hash, p->sha))
            rc = fail("Bad SHA-256 for %s", p->id);
        else
            rc = change(p, fd, false, (!manual || p != root) && (!old || old->automatic));
        if (fd >= 0 && fd != local)
            ciel_close(fd);
    }
    if (local >= 0)
        close(local);
    return rc;
}

int pkg_install(const char *id) { return install(id, true); }

static package_t *dependent(const char *id)
{
    for (package_t *p = installed; p; p = p->next) {
        char deps[256], *next = strcpy(deps, p->deps), *min, *name;
        while ((name = dependency(&next, &min)))
            if (!strcmp(name, id))
                return p;
    }
    return NULL;
}

int pkg_remove(const char *id)
{
    package_t *p = pkg_find(installed, id), *user = dependent(id);
    if (user)
        return fail("Required by %s", user->id);
    return p ? change(p, -1, true, false) : fail("Not installed");
}

int pkg_autoremove(void)
{
    for (;;) {
        package_t *p = installed;
        while (p && (!p->automatic || dependent(p->id)))
            p = p->next;
        if (!p)
            return 0;
        if (pkg_remove(p->id))
            return -1;
    }
}

int pkg_upgrade(void)
{
    for (package_t *p = available; p; p = p->next) {
        package_t *old = pkg_find(installed, p->id);
        if (old && pkg_same_origin(old, p) && pkg_compare(p, old) > 0 && install(p->id, false))
            return -1;
    }
    return 0;
}
