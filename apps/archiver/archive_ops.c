#include "archiver.h"
#include <ciel/crypto.h>
#include <ciel/file_icons.h>
#include <ciel/string.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <tar.h>
#include <unistd.h>
#include <zip.h>

static bool has_suffix_ci(const char *name, const char *suffix)
{
    size_t n = strlen(name), m = strlen(suffix);
    if (n < m)
        return false;
    for (size_t i = 0; i < m; i++) {
        char c = name[n - m + i];
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        if (c != suffix[i])
            return false;
    }
    return true;
}

static int strcasecmp_ascii(const char *a, const char *b)
{
    for (;; a++, b++) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (ca >= 'A' && ca <= 'Z') ca += 'a' - 'A';
        if (cb >= 'A' && cb <= 'Z') cb += 'a' - 'A';
        if (ca != cb || !ca)
            return (int)ca - (int)cb;
    }
}

static void append_str(char *dst, size_t cap, const char *src)
{
    size_t used = strlen(dst);
    if (used < cap)
        ciel_strlcpy(dst + used, src, cap - used);
}

static void append_u32(char *dst, size_t cap, uint32_t value)
{
    char tmp[12];
    ciel_u32(tmp, value);
    append_str(dst, cap, tmp);
}

const char *arch_basename(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' && p[1])
            base = p + 1;
    return base;
}

static const struct {
    const char *label, *suffix;
    int method;
} formats[ARCH_FMT_COUNT] = {
    [ARCH_FMT_NONE] = {"No archive", "", 0},
    [ARCH_FMT_ZIP] = {"ZIP Deflate", ".zip", ZIP_DEFLATE},
    [ARCH_FMT_STORE] = {"ZIP Store", ".zip", ZIP_STORE},
    [ARCH_FMT_ZIP_BZ] = {"ZIP BZip2", ".zip", ZIP_BZIP2},
    [ARCH_FMT_ZIP_LZMA] = {"ZIP LZMA", ".zip", ZIP_LZMA},
    [ARCH_FMT_ZIP_ZSTD] = {"ZIP Zstd", ".zip", ZIP_ZSTD},
    [ARCH_FMT_TAR] = {"TAR", ".tar", TAR_COMP_NONE},
    [ARCH_FMT_TGZ] = {"TAR.GZ", ".tar.gz", TAR_COMP_GZIP},
    [ARCH_FMT_TBZ] = {"TAR.BZ2", ".tar.bz2", TAR_COMP_BZIP2},
    [ARCH_FMT_TXZ] = {"TAR.XZ", ".tar.xz", TAR_COMP_XZ},
    [ARCH_FMT_TZST] = {"TAR.ZST", ".tar.zst", TAR_COMP_ZSTD},
    [ARCH_FMT_GZ] = {"Gzip (.gz)", ".gz", ARCHIVE_GZIP},
    [ARCH_FMT_BZ] = {"BZip2 (.bz2)", ".bz2", ARCHIVE_BZIP2},
    [ARCH_FMT_XZ] = {"XZ (.xz)", ".xz", ARCHIVE_XZ},
    [ARCH_FMT_ZST] = {"Zstd (.zst)", ".zst", ARCHIVE_ZSTD},
    [ARCH_FMT_LZMA] = {"LZMA (.lzma)", ".lzma", ARCHIVE_LZMA},
};

const char *arch_format_name(int format, bool creating)
{
    return !creating && format == ARCH_FMT_ZIP ? "ZIP" : formats[format].label;
}

const char *arch_suggest(const archiver_t *a, char name[CIEL_NAME_MAX])
{
    const char *suffix = formats[a->format].suffix;
    const char *base = a->format >= ARCH_FMT_GZ && a->entry_count ?
                       arch_basename(a->entries[0].path) : "archive";
    ciel_strlcpy(name, base, CIEL_NAME_MAX - strlen(suffix));
    append_str(name, CIEL_NAME_MAX, suffix);
    return strrchr(suffix, '.') + 1;
}

void arch_format_size(char out[24], uint64_t bytes)
{
    static const char *const units[] = {" B", " KiB", " MiB", " GiB"};
    unsigned unit = 0;
    uint64_t rem = 0;
    while (bytes >= 1024 && unit < 3) {
        rem = bytes & 1023u;
        bytes >>= 10;
        unit++;
    }
    ciel_u32(out, (uint32_t)bytes);
    if (unit && bytes < 10) {
        unsigned tenth = (unsigned)((rem * 10u) >> 10);
        if (tenth) {
            append_str(out, 24, ".");
            append_u32(out, 24, tenth);
        }
    }
    append_str(out, 24, units[unit]);
}

static void classify_file(const char *name, bool dir, const char **icon, const char **type)
{
    if (dir) {
        *icon = "folder";
        *type = "Folder";
        return;
    }
    for (size_t i = 0; i < sizeof(ciel_file_icons) / sizeof(*ciel_file_icons); i++) {
        if (has_suffix_ci(name, ciel_file_icons[i].suffix)) {
            *icon = ciel_file_icons[i].icon;
            *type = ciel_file_icons[i].type;
            return;
        }
    }
    *icon = "file";
    *type = "File";
}

static void set_status(archiver_t *a, const char *text, bool error)
{
    ciel_strlcpy(a->status, text ? text : "", sizeof(a->status));
    a->status_error = error;
}

static bool push_entry(archiver_t *a, const char *path, const char *source, uint32_t size, bool dir)
{
    if (a->entry_count >= ARCH_MAX_ENTRIES)
        return false;
    if (a->entry_count == a->entry_cap) {
        unsigned next = a->entry_cap ? a->entry_cap * 2 : 32;
        if (next > ARCH_MAX_ENTRIES)
            next = ARCH_MAX_ENTRIES;
        arch_entry_t *grown = realloc(a->entries, next * sizeof(*grown));
        if (!grown)
            return false;
        a->entries = grown;
        a->entry_cap = next;
    }
    arch_entry_t *e = &a->entries[a->entry_count++];
    ciel_strlcpy(e->path, path, sizeof(e->path));
    ciel_strlcpy(e->source, source ? source : "", sizeof(e->source));
    e->size = dir ? 0 : size;
    e->dir = dir;
    if (!dir)
        a->total_bytes += size;
    return true;
}

static void reset(archiver_t *a, bool reuse_password)
{
    if (!reuse_password)
        ciel_secret_clear(a->password, sizeof(a->password));
    a->entry_count = 0;
    a->row_count = 0;
    a->total_bytes = 0;
    a->format = ARCH_FMT_NONE;
    a->creating = false;
    a->archive_path[0] = 0;
    a->subdir[0] = 0;
    a->selected = 0;
    a->scroll = 0;
    set_status(a, "", false);
}

void arch_clear(archiver_t *a)
{
    reset(a, false);
}

void arch_choose(archiver_t *a, int format)
{
    if (format >= ARCH_FMT_TAR)
        ciel_secret_clear(a->password, sizeof(a->password));
    a->format = format;
    set_status(a, "", false);
}

void arch_start_new(archiver_t *a, int format)
{
    arch_clear(a);
    a->creating = true;
    arch_choose(a, format);
    arch_rebuild_rows(a);
}

typedef struct {
    int in, out;
    unsigned bytes, left;
    bool encoding;
} single_t;

static int single_pull(void *ctx, void *dst, unsigned n)
{
    single_t *s = ctx;
    if (s->encoding && n > s->left)
        n = s->left + 1;
    int got = read(s->in, dst, n);
    if (s->encoding) {
        if ((unsigned)got > s->left || (!got && s->left))
            return -1;
        s->left -= got;
    }
    return got;
}

static int single_push(void *ctx, const void *data, unsigned n)
{
    single_t *s = ctx;
    s->bytes += n;
    if (s->out < 0)
        return 0;
    const uint8_t *p = data;
    while (n) {
        ssize_t got = write(s->out, p, n);
        if (got <= 0)
            return -1;
        p += got;
        n -= got;
    }
    return 0;
}

static int index_entry_cb(void *ctx, const char *path, uint32_t size, int dir)
{
    archiver_t *a = ctx;
    return push_entry(a, path, NULL, size, dir != 0) ? 0 : -1;
}

static int index_data_cb(void *ctx, const void *block, unsigned bytes)
{
    (void)ctx; (void)block; (void)bytes;
    return 0;
}

static int read_archive(archiver_t *a, int fd, archive_sink_t sink)
{
    if (a->format != ARCH_FMT_ZIP)
        return tar_read(fd, ARCH_MAX_ENTRIES, ARCH_MAX_PAYLOAD, sink);
    zip_options_t opt = {.password = *a->password ? a->password : NULL};
    return zip_read(fd, ARCH_MAX_ENTRIES, ARCH_MAX_PAYLOAD, sink, &opt);
}

static int inspect(archiver_t *a, int fd)
{
    int comp = archive_detect(fd);
    if (comp < 0)
        return -1;
    const char *base = arch_basename(a->archive_path);
    uint8_t h[4];
    archive_sink_t sink = {a, index_entry_cb, index_data_cb};
    if (pread(fd, h, 4, 0) == 4 && (!memcmp(h, "PK\003\004", 4) || !memcmp(h, "PK\005\006", 4))) {
        a->format = ARCH_FMT_ZIP;
        return read_archive(a, fd, sink);
    }
    if (!comp && has_suffix_ci(base, ".lzma")) {
        comp = ARCHIVE_LZMA;
    } else {
        a->format = ARCH_FMT_TAR + comp;
        int rc = read_archive(a, fd, sink);
        if (!comp || rc != TAR_ERR_NOT_TAR)
            return rc ? -1 : 0;
    }
    /* TAR inspection uses pread. Count a single stream from byte zero
     * rather than trusting a filename or a truncated trailer size. */
    single_t s = {.in = fd, .out = -1};
    codec_stream_t io = {&s, single_pull, single_push};
    if (archive_decompress(io, comp, ARCH_MAX_PAYLOAD))
        return -1;
    a->format = ARCH_FMT_GZ + comp - ARCHIVE_GZIP;
    char name[CIEL_NAME_MAX];
    ciel_strlcpy(name, base, sizeof(name));
    char *dot = strrchr(name, '.');
    if (dot)
        *dot = 0;
    if (!*name || !strcmp(name, ".") || !strcmp(name, ".."))
        ciel_strlcpy(name, "data", sizeof(name));
    return index_entry_cb(a, name, s.bytes, 0);
}

int arch_open(archiver_t *a, const char *path, bool reuse_password)
{
    char copy[CIEL_PATH_MAX];
    ciel_strlcpy(copy, path, sizeof(copy));
    reset(a, reuse_password);
    ciel_strlcpy(a->archive_path, copy, sizeof(a->archive_path));
    path = a->archive_path;
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        arch_clear(a);
        set_status(a, "Could not open archive", true);
        return -1;
    }
    int rc = inspect(a, fd);
    close(fd);
    if (rc) {
        arch_clear(a);
        if (rc == ZIP_ERR_PASSWORD || rc == ZIP_ERR_BAD_PASSWORD)
            set_status(a, "ZIP password required", false);
        else
            set_status(a, rc == ZIP_ERR_AUTH ? "Authentication failed" : "Invalid or damaged archive", true);
        return rc;
    }
    if (a->format != ARCH_FMT_ZIP)
        ciel_secret_clear(a->password, sizeof(a->password));
    char msg[96] = "Opened ";
    append_str(msg, sizeof(msg), arch_basename(path));
    set_status(a, msg, false);
    arch_rebuild_rows(a);
    return 0;
}

static bool has_staged_path(const archiver_t *a, const char *rel)
{
    for (unsigned i = 0; i < a->entry_count; i++)
        if (!strcmp(a->entries[i].path, rel))
            return true;
    return false;
}

int arch_add_file(archiver_t *a, const char *disk_path)
{
    if (!a->creating)
        arch_start_new(a, ARCH_FMT_ZIP);
    if (a->format >= ARCH_FMT_GZ && a->entry_count) {
        set_status(a, "Single file only", true);
        return -1;
    }
    ciel_dirent_t st;
    if (ciel_stat(disk_path, &st) < 0 || st.type != CIEL_DIRENT_FILE) {
        set_status(a, "Skipped unreadable file", true);
        return -1;
    }
    if (st.size > ARCH_MAX_PAYLOAD || a->total_bytes + st.size > ARCH_MAX_PAYLOAD) {
        set_status(a, "Archive payload limit reached", true);
        return -1;
    }
    char rel[CIEL_PATH_MAX];
    const char *base = arch_basename(disk_path);
    if (*a->subdir) {
        ciel_strlcpy(rel, a->subdir, sizeof(rel));
        append_str(rel, sizeof(rel), "/");
        append_str(rel, sizeof(rel), base);
    } else {
        ciel_strlcpy(rel, base, sizeof(rel));
    }
    if (has_staged_path(a, rel)) {
        set_status(a, "Item already in archive", true);
        return -1;
    }
    if (!push_entry(a, rel, disk_path, (uint32_t)st.size, false)) {
        set_status(a, "Archive entry limit reached", true);
        return -1;
    }
    char msg[96] = "Added ";
    append_str(msg, sizeof(msg), base);
    set_status(a, msg, false);
    arch_rebuild_rows(a);
    return 0;
}

static int stage_dir_recursive(archiver_t *a, const char *disk_dir, const char *rel_prefix,
                               unsigned depth, unsigned *added)
{
    if (depth > 8 || a->entry_count >= ARCH_MAX_ENTRIES)
        return 0;
    if (*rel_prefix && !has_staged_path(a, rel_prefix)) {
        if (!push_entry(a, rel_prefix, disk_dir, 0, true))
            return -1;
    }
    int dirfd = ciel_opendir(disk_dir);
    if (dirfd < 0)
        return -1;
    ciel_dirent_t ent;
    while (ciel_readdir(dirfd, &ent) > 0) {
        if (!strcmp(ent.name, ".") || !strcmp(ent.name, ".."))
            continue;
        char child_disk[CIEL_PATH_MAX];
        if (ciel_path_join(disk_dir, ent.name, child_disk, sizeof(child_disk)) < 0)
            continue;
        char child_rel[CIEL_PATH_MAX];
        if (*rel_prefix) {
            if (strlen(rel_prefix) + 1 + strlen(ent.name) >= sizeof(child_rel))
                continue;
            ciel_strlcpy(child_rel, rel_prefix, sizeof(child_rel));
            append_str(child_rel, sizeof(child_rel), "/");
            append_str(child_rel, sizeof(child_rel), ent.name);
        } else {
            ciel_strlcpy(child_rel, ent.name, sizeof(child_rel));
        }
        if (ent.type == CIEL_DIRENT_DIR) {
            if (stage_dir_recursive(a, child_disk, child_rel, depth + 1, added) < 0) {
                ciel_close(dirfd);
                return -1;
            }
        } else if (ent.type == CIEL_DIRENT_FILE) {
            if (ent.size > ARCH_MAX_PAYLOAD || a->total_bytes + ent.size > ARCH_MAX_PAYLOAD)
                continue;
            if (!has_staged_path(a, child_rel)) {
                if (!push_entry(a, child_rel, child_disk, (uint32_t)ent.size, false)) {
                    ciel_close(dirfd);
                    return -1;
                }
                (*added)++;
            }
        }
    }
    ciel_close(dirfd);
    return 0;
}

int arch_add_folder(archiver_t *a, const char *disk_dir)
{
    if (a->format >= ARCH_FMT_GZ) {
        set_status(a, "Select ZIP or TAR for folders", true);
        return -1;
    }
    if (!a->creating)
        arch_start_new(a, ARCH_FMT_ZIP);
    const char *base = arch_basename(disk_dir);
    char prefix[CIEL_PATH_MAX] = "";
    if (*base && strcmp(base, "/")) {
        if (*a->subdir) {
            ciel_strlcpy(prefix, a->subdir, sizeof(prefix));
            append_str(prefix, sizeof(prefix), "/");
        }
        append_str(prefix, sizeof(prefix), base);
    }
    unsigned added = 0;
    int rc = stage_dir_recursive(a, disk_dir, prefix, 0, &added);
    char msg[96] = "Added ";
    append_u32(msg, sizeof(msg), added);
    append_str(msg, sizeof(msg), added == 1 ? " file from folder" : " files from folder");
    set_status(a, rc < 0 ? "Folder partially added (limit reached)" : msg, rc < 0);
    arch_rebuild_rows(a);
    return rc;
}

bool arch_remove_selected(archiver_t *a)
{
    if (!a->creating || a->selected >= a->row_count)
        return false;
    const arch_row_t *r = &a->rows[a->selected];
    if (r->parent_link)
        return false;
    char target[CIEL_PATH_MAX];
    ciel_strlcpy(target, r->full_path, sizeof(target));
    size_t tlen = strlen(target);
    bool is_dir = r->dir;
    unsigned dst = 0;
    uint64_t bytes = 0;
    for (unsigned i = 0; i < a->entry_count; i++) {
        const char *p = a->entries[i].path;
        bool match = !strcmp(p, target) ||
                     (is_dir && !strncmp(p, target, tlen) && p[tlen] == '/');
        if (match)
            continue;
        if (dst != i)
            a->entries[dst] = a->entries[i];
        if (!a->entries[dst].dir)
            bytes += a->entries[dst].size;
        dst++;
    }
    if (dst == a->entry_count)
        return false;
    a->entry_count = dst;
    a->total_bytes = bytes;
    set_status(a, "Removed item from archive", false);
    arch_rebuild_rows(a);
    return true;
}

/* Streaming archive creation */
typedef struct {
    const archiver_t *a;
    unsigned idx;
    int fd;
} save_src_t;

static int save_next(void *ctx, char *path, unsigned cap, uint32_t *size, int *dir)
{
    save_src_t *s = ctx;
    if (s->fd >= 0) {
        close(s->fd);
        s->fd = -1;
    }
    if (s->idx >= s->a->entry_count)
        return 0;
    const arch_entry_t *e = &s->a->entries[s->idx++];
    if (strlen(e->path) >= cap)
        return -1;
    ciel_strlcpy(path, e->path, cap);
    *size = e->size;
    *dir = e->dir ? 1 : 0;
    if (!e->dir && e->size) {
        s->fd = open(e->source, O_RDONLY);
        if (s->fd < 0)
            return -1;
    }
    return 1;
}

static int save_read(void *ctx, void *dst, unsigned bytes)
{
    save_src_t *s = ctx;
    if (s->fd < 0)
        return -1;
    ssize_t got = read(s->fd, dst, bytes);
    return got < 0 ? -1 : (int)got;
}

/* Never truncate the destination while the codec may still fail. */
typedef struct {
    int fd, expected;
    char path[CIEL_PATH_MAX];
} output_t;

static int start_output(output_t *out, const char *path, bool replace)
{
    char temp[CIEL_PATH_MAX];
    size_t dir = arch_basename(path) - path;
    if (dir + 24 >= sizeof(temp))
        return -1;
    memcpy(temp, path, dir);
    ciel_strlcpy(temp + dir, ".archiver-", sizeof(temp) - dir);
    append_u32(temp, sizeof(temp), ciel_getpid());
    if (!strcmp(temp, path))
        return -1;
    struct stat st;
    if (!lstat(path, &st) && !S_ISREG(st.st_mode))
        return -1;
    ciel_strlcpy(out->path, path, sizeof(out->path));
    out->expected = replace ? ciel_open(path) : CIEL_ERR_NOT_FOUND;
    if (out->expected == CIEL_ERR_NOT_FOUND)
        out->expected = -1;
    else if (out->expected < 0)
        return -1;
    out->fd = ciel_open_flags(temp, CIEL_O_RDWR | CIEL_O_STAGED);
    if (out->fd < 0 && out->expected >= 0)
        ciel_close(out->expected);
    return out->fd < 0 ? -1 : 0;
}

static int finish_output(output_t *out, int rc)
{
    if (out->fd < 0)
        return rc;
    if (!rc && ciel_publish_file(out->path, out->expected, out->fd))
        rc = -1;
    if (rc)
        ciel_close(out->fd);
    if (out->expected >= 0)
        ciel_close(out->expected);
    out->fd = -1;
    return rc;
}

int arch_save(archiver_t *a, const char *dest_path)
{
    if (!a->creating)
        return -1;
    int fmt = a->format;
    if (fmt >= ARCH_FMT_GZ && (a->entry_count != 1 || a->entries[0].dir)) {
        set_status(a, "Select exactly one file", true);
        return -1;
    }
    for (unsigned i = 0; i < a->entry_count; i++) {
        if (!strcmp(dest_path, a->entries[i].source)) {
            set_status(a, "Choose a different destination", true);
            return -1;
        }
    }
    output_t out;
    if (start_output(&out, dest_path, true)) {
        set_status(a, "Could not create destination file", true);
        return -1;
    }
    save_src_t src = {.a = a, .idx = 0, .fd = -1};
    archive_source_t source = {&src, save_next, save_read};
    int method = formats[fmt].method, rc;
    if (fmt < ARCH_FMT_TAR) {
        zip_options_t opt = {method, *a->password ? a->password : NULL};
        rc = zip_write(out.fd, &opt, source);
    } else if (fmt < ARCH_FMT_GZ) {
        rc = tar_write(out.fd, method, source);
    } else {
        src.fd = open(a->entries[0].source, O_RDONLY);
        single_t s = {.in = src.fd, .out = out.fd, .encoding = true, .left = a->entries[0].size};
        codec_stream_t io = {&s, single_pull, single_push};
        rc = src.fd < 0 ? -1 : archive_compress(io, method);
    }
    if (src.fd >= 0)
        close(src.fd);
    if (finish_output(&out, rc)) {
        set_status(a, rc == ZIP_ERR_ENTROPY ? "Secure randomness unavailable" :
                      rc ? "Failed while writing archive" : "Could not publish archive", true);
        return -1;
    }
    if (arch_open(a, dest_path, true) == 0) {
        char msg[96] = "Saved ";
        append_str(msg, sizeof(msg), arch_basename(a->archive_path));
        set_status(a, msg, false);
    }
    return 0;
}

/* Streaming archive extraction */
typedef struct {
    const char *dest_dir;
    const char *prefix;
    size_t prefix_len;
    bool prefix_dir, replace;
    output_t out;
    const char *archive;
    unsigned files;
} extract_t;

static int mkdirs_for(const char *path, size_t root, bool include_leaf)
{
    char buf[CIEL_PATH_MAX];
    ciel_strlcpy(buf, path, sizeof(buf));
    for (char *p = buf + root; ; p++) {
        if (*p && *p != '/')
            continue;
        if (!*p && !include_leaf)
            return 0;
        char saved = *p;
        *p = 0;
        struct stat st;
        if (lstat(buf, &st) ? ciel_mkdir(buf) != 0 : !S_ISDIR(st.st_mode))
            return -1;
        if (!saved)
            return 0;
        *p = saved;
    }
}

static int extract_entry_cb(void *ctx, const char *path, uint32_t size, int dir)
{
    extract_t *ex = ctx;
    (void)size;
    if (finish_output(&ex->out, 0))
        return -1;
    const char *rel = path;
    if (ex->prefix && *ex->prefix) {
        if (ex->prefix_dir) {
            if (!strcmp(path, ex->prefix))
                rel = arch_basename(ex->prefix);
            else if (!strncmp(path, ex->prefix, ex->prefix_len) && path[ex->prefix_len] == '/') {
                /* Keep selected folder name as top-level in destination */
                const char *parent_end = ex->prefix + ex->prefix_len;
                while (parent_end > ex->prefix && parent_end[-1] != '/')
                    parent_end--;
                rel = path + (size_t)(parent_end - ex->prefix);
            } else {
                return 0;
            }
        } else {
            if (strcmp(path, ex->prefix))
                return 0;
            rel = arch_basename(path);
        }
    }
    char full[CIEL_PATH_MAX];
    if (ciel_path_join(ex->dest_dir, rel, full, sizeof(full)) < 0)
        return -1;
    if (mkdirs_for(full, strlen(ex->dest_dir), dir))
        return -1;
    if (dir)
        return 0;
    if (!strcmp(full, ex->archive) || start_output(&ex->out, full, ex->replace))
        return -1;
    ex->files++;
    return 0;
}

static int extract_data_cb(void *ctx, const void *block, unsigned bytes)
{
    extract_t *ex = ctx;
    return single_push(&(single_t){.out = ex->out.fd}, block, bytes);
}

int arch_extract(archiver_t *a, const char *dest_dir, const char *only_prefix, bool only_dir, bool replace)
{
    if (a->creating || a->format == ARCH_FMT_NONE || !*a->archive_path)
        return -1;
    if (!replace && only_prefix) {
        char target[CIEL_PATH_MAX];
        struct stat st;
        if (ciel_path_join(dest_dir, arch_basename(only_prefix), target, sizeof(target)) ||
            !lstat(target, &st)) {
            set_status(a, "Destination already exists or path too long", true);
            return -1;
        }
    }
    int fd = open(a->archive_path, O_RDONLY);
    if (fd < 0) {
        set_status(a, "Could not reopen archive", true);
        return -1;
    }
    extract_t ex = {
        .dest_dir = dest_dir,
        .prefix = only_prefix,
        .prefix_len = only_prefix ? strlen(only_prefix) : 0,
        .prefix_dir = only_dir,
        .replace = replace,
        .out.fd = -1,
        .archive = a->archive_path,
    };
    archive_sink_t sink = {&ex, extract_entry_cb, extract_data_cb};
    int rc;
    if (a->format >= ARCH_FMT_GZ) {
        const arch_entry_t *e = a->entries;
        rc = extract_entry_cb(&ex, e->path, e->size, 0);
        single_t s = {.in = fd, .out = ex.out.fd};
        codec_stream_t io = {&s, single_pull, single_push};
        if (!rc && (archive_decompress(io, formats[a->format].method, e->size) || s.bytes != e->size))
            rc = -1;
    } else {
        rc = read_archive(a, fd, sink);
        if (a->format != ARCH_FMT_ZIP && rc)
            rc = -1;
    }
    rc = finish_output(&ex.out, rc);
    close(fd);
    if (rc) {
        if (rc == ZIP_ERR_PASSWORD || rc == ZIP_ERR_BAD_PASSWORD)
            set_status(a, "ZIP password required", false);
        else
            set_status(a, rc == ZIP_ERR_AUTH ? "Authentication failed" : "Extraction failed", true);
        return rc;
    }
    char msg[96] = "Extracted ";
    append_u32(msg, sizeof(msg), ex.files);
    append_str(msg, sizeof(msg), ex.files == 1 ? " file to " : " files to ");
    append_str(msg, sizeof(msg), arch_basename(dest_dir));
    set_status(a, msg, false);
    return 0;
}

/* Row model & sorting */
static bool push_row(archiver_t *a, const arch_row_t *row)
{
    if (a->row_count == a->row_cap) {
        unsigned next = a->row_cap ? a->row_cap * 2 : 32;
        arch_row_t *grown = realloc(a->rows, next * sizeof(*grown));
        if (!grown)
            return false;
        a->rows = grown;
        a->row_cap = next;
    }
    a->rows[a->row_count++] = *row;
    return true;
}

static int compare_rows(const archiver_t *a, const arch_row_t *x, const arch_row_t *y)
{
    if (x->parent_link != y->parent_link)
        return x->parent_link ? -1 : 1;
    if (x->dir != y->dir)
        return x->dir ? -1 : 1;
    int d = 0;
    if (a->sort == COL_SIZE) {
        if (x->size != y->size)
            d = x->size < y->size ? -1 : 1;
    } else if (a->sort == COL_TYPE) {
        d = strcasecmp_ascii(x->type, y->type);
    } else if (a->sort == COL_PATH) {
        d = strcasecmp_ascii(x->full_path, y->full_path);
    }
    if (!d)
        d = strcasecmp_ascii(x->name, y->name);
    return a->descending ? -d : d;
}

void arch_rebuild_rows(archiver_t *a)
{
    a->row_count = 0;
    if (!a->flat && *a->subdir) {
        arch_row_t up = {
            .icon = "up",
            .type = "Parent folder",
            .entry_index = -1,
            .dir = true,
            .parent_link = true,
        };
        ciel_strlcpy(up.name, "..", sizeof(up.name));
        push_row(a, &up);
    }

    size_t sub_len = strlen(a->subdir);
    for (unsigned i = 0; i < a->entry_count; i++) {
        const arch_entry_t *e = &a->entries[i];
        if (a->flat) {
            arch_row_t r = {.size = e->size, .entry_index = (int)i, .dir = e->dir};
            ciel_strlcpy(r.name, arch_basename(e->path), sizeof(r.name));
            ciel_strlcpy(r.full_path, e->path, sizeof(r.full_path));
            classify_file(r.name, r.dir, &r.icon, &r.type);
            push_row(a, &r);
            continue;
        }
        const char *rest = e->path;
        if (sub_len) {
            if (strncmp(e->path, a->subdir, sub_len) || e->path[sub_len] != '/')
                continue;
            rest = e->path + sub_len + 1;
        }
        if (!*rest)
            continue;
        const char *slash = strchr(rest, '/');
        if (slash) {
            size_t n = (size_t)(slash - rest);
            if (n >= CIEL_NAME_MAX) n = CIEL_NAME_MAX - 1;
            char child[CIEL_NAME_MAX];
            memcpy(child, rest, n);
            child[n] = 0;
            bool dup = false;
            for (unsigned j = 0; j < a->row_count; j++) {
                if (a->rows[j].dir && !a->rows[j].parent_link && !strcmp(a->rows[j].name, child)) {
                    a->rows[j].size += e->size;
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                arch_row_t r = {.size = e->size, .entry_index = -1, .dir = true};
                ciel_strlcpy(r.name, child, sizeof(r.name));
                if (sub_len) {
                    ciel_strlcpy(r.full_path, a->subdir, sizeof(r.full_path));
                    append_str(r.full_path, sizeof(r.full_path), "/");
                    append_str(r.full_path, sizeof(r.full_path), child);
                } else {
                    ciel_strlcpy(r.full_path, child, sizeof(r.full_path));
                }
                classify_file(r.name, true, &r.icon, &r.type);
                push_row(a, &r);
            }
        } else {
            bool dup = false;
            if (e->dir) {
                for (unsigned j = 0; j < a->row_count; j++) {
                    if (a->rows[j].dir && !a->rows[j].parent_link && !strcmp(a->rows[j].name, rest)) {
                        a->rows[j].entry_index = (int)i;
                        dup = true;
                        break;
                    }
                }
            }
            if (!dup) {
                arch_row_t r = {.size = e->size, .entry_index = (int)i, .dir = e->dir};
                ciel_strlcpy(r.name, rest, sizeof(r.name));
                ciel_strlcpy(r.full_path, e->path, sizeof(r.full_path));
                classify_file(r.name, r.dir, &r.icon, &r.type);
                push_row(a, &r);
            }
        }
    }

    /* Simple insertion sort: tiny code size, fast for <= 256 rows. */
    for (unsigned i = 1; i < a->row_count; i++) {
        arch_row_t cur = a->rows[i];
        unsigned j = i;
        while (j > 0 && compare_rows(a, &cur, &a->rows[j - 1]) < 0) {
            a->rows[j] = a->rows[j - 1];
            j--;
        }
        a->rows[j] = cur;
    }
    if (a->selected >= a->row_count)
        a->selected = a->row_count ? a->row_count - 1 : 0;
    if (a->scroll > a->selected)
        a->scroll = a->selected;
}
