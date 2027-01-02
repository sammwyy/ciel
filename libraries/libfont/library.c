#include <ciel/api.h>
#include <ciel/errors.h>
#include <ciel/string.h>
#include <font.h>
#include <stdbool.h>

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static unsigned be32(const uint8_t *p) { return (be16(p) << 16) | be16(p + 2); }
static unsigned le32(const uint8_t *p)
{
    return (unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24);
}

static bool read_at(int fd, unsigned pos, uint8_t *buf, unsigned len)
{
    if (ciel_seek(fd, pos) < 0)
        return false;
    while (len) {
        int n = ciel_read(fd, buf, len);
        if (n <= 0)
            return false;
        buf += n;
        len -= (unsigned)n;
    }
    return true;
}

static int ci_cmp(const char *a, const char *b)
{
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb)
            return (int)ca - (int)cb;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

static bool ends_with_ci(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && ci_cmp(s + ls - lf, suffix) == 0;
}

static bool is_font_filename(const char *name)
{
    return ends_with_ci(name, ".ttf") || ends_with_ci(name, ".otf") ||
           ends_with_ci(name, ".psf") || ends_with_ci(name, ".psfu");
}

static const char *base_name(const char *path)
{
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static unsigned scope_from_path(const char *path)
{
    char dir[512];
    if (!ciel_path(CIEL_PATH_FONTS, NULL, dir, sizeof(dir))) {
        size_t n = strlen(dir);
        if (!strncmp(path, dir, n) && path[n] == '/')
            return CIEL_FONT_SCOPE_SYSTEM;
    }
    if (!ciel_path(CIEL_PATH_GLOBAL_FONTS, NULL, dir, sizeof(dir))) {
        size_t n = strlen(dir);
        if (!strncmp(path, dir, n) && path[n] == '/')
            return CIEL_FONT_SCOPE_GLOBAL;
    }
    if (!ciel_path(CIEL_PATH_USER_FONTS, NULL, dir, sizeof(dir))) {
        size_t n = strlen(dir);
        if (!strncmp(path, dir, n) && path[n] == '/')
            return CIEL_FONT_SCOPE_USER;
    }
    return CIEL_FONT_SCOPE_EXTERNAL;
}

static void fallback_name_from_file(const char *filename, char *out, size_t cap)
{
    size_t i = 0;
    const char *dot = strrchr(filename, '.');
    size_t limit = dot ? (size_t)(dot - filename) : strlen(filename);
    while (i < limit && i + 1 < cap) {
        char c = filename[i];
        out[i] = (c == '_' || c == '-') ? ' ' : c;
        i++;
    }
    out[i] = 0;
}

static void read_name_string(int fd, unsigned offset, unsigned length,
                             unsigned platform, char *dst, size_t cap)
{
    if (!length || cap < 2)
        return;
    uint8_t raw[192];
    if (length > sizeof(raw))
        length = sizeof(raw);
    if (!read_at(fd, offset, raw, length))
        return;
    size_t out = 0;
    if (platform == 3 || platform == 0) {
        for (unsigned i = 0; i + 1 < length && out + 1 < cap; i += 2) {
            unsigned code = be16(raw + i);
            if (code >= 32 && code < 127)
                dst[out++] = (char)code;
            else if (code == 0x00A9) {
                if (out + 3 < cap) {
                    dst[out++] = '(';
                    dst[out++] = 'c';
                    dst[out++] = ')';
                }
            }
        }
    } else {
        for (unsigned i = 0; i < length && out + 1 < cap; i++) {
            if (raw[i] >= 32 && raw[i] < 127)
                dst[out++] = (char)raw[i];
        }
    }
    dst[out] = 0;
}

static void parse_name_table(int fd, unsigned table_at, unsigned table_len,
                             ciel_font_info_t *info)
{
    uint8_t hdr[6];
    if (table_len < 6 || !read_at(fd, table_at, hdr, 6))
        return;
    unsigned count = be16(hdr + 2);
    unsigned str_off = be16(hdr + 4);
    if (count > 256 || str_off >= table_len)
        return;
    unsigned best_pri[6] = {0};
    for (unsigned i = 0; i < count; i++) {
        uint8_t rec[12];
        if (6 + (i + 1) * 12 > table_len || !read_at(fd, table_at + 6 + i * 12, rec, 12))
            break;
        unsigned platform = be16(rec);
        unsigned encoding = be16(rec + 2);
        unsigned lang = be16(rec + 4);
        unsigned name_id = be16(rec + 6);
        unsigned len = be16(rec + 8);
        unsigned off = be16(rec + 10);
        if (name_id > 5 || name_id == 3)
            continue;
        if (str_off + off > table_len || len > table_len - str_off - off)
            continue;
        unsigned pri = 0;
        if (platform == 3 && encoding == 1 && lang == 0x0409) pri = 4;
        else if (platform == 3 && encoding == 1) pri = 3;
        else if (platform == 0) pri = 2;
        else if (platform == 1 && encoding == 0) pri = 1;
        if (pri <= best_pri[name_id])
            continue;
        char *target = NULL;
        size_t cap = 0;
        if (name_id == 1) { target = info->family; cap = sizeof(info->family); }
        else if (name_id == 2) { target = info->style; cap = sizeof(info->style); }
        else if (name_id == 4) { target = info->full_name; cap = sizeof(info->full_name); }
        else if (name_id == 5) { target = info->version; cap = sizeof(info->version); }
        else if (name_id == 0) { target = info->copyright; cap = sizeof(info->copyright); }
        if (!target)
            continue;
        read_name_string(fd, table_at + str_off + off, len, platform, target, cap);
        if (target[0])
            best_pri[name_id] = pri;
    }
}

int ciel_font_probe(const char *path, ciel_font_info_t *out)
{
    if (!path || !*path || !out)
        return CIEL_ERR_INVALID;
    memset(out, 0, sizeof(*out));
    strlcpy(out->path, path, sizeof(out->path));
    strlcpy(out->filename, base_name(path), sizeof(out->filename));
    out->scope = scope_from_path(path);

    int fd = ciel_open(path);
    if (fd < 0)
        return fd;

    uint64_t bytes = 0;
    uint8_t hdr[32];
    if (ciel_file_size(fd, &bytes) || bytes < 12 || bytes > 16u * 1024u * 1024u) {
        ciel_close(fd);
        return CIEL_ERR_INVALID;
    }
    out->size_bytes = (unsigned)bytes;

    unsigned head_len = bytes < 32 ? (unsigned)bytes : 32;
    if (!read_at(fd, 0, hdr, head_len)) {
        ciel_close(fd);
        return CIEL_ERR_IO;
    }

    /* Check PSF2 bitmap font */
    if (head_len >= 32 && le32(hdr) == 0x864ab572u && le32(hdr + 4) == 0) {
        unsigned count = le32(hdr + 16);
        unsigned charsize = le32(hdr + 20);
        unsigned h = le32(hdr + 24);
        unsigned w = le32(hdr + 28);
        out->format = CIEL_FONT_FMT_PSF2;
        out->glyphs = count;
        out->is_mono = 1;
        out->supported = (w == 8 && h == 16 && charsize == 16 && count > 0) ? 1u : 0u;
        fallback_name_from_file(out->filename, out->family, sizeof(out->family));
        strlcpy(out->style, "Bitmap 8x16", sizeof(out->style));
        strlcpy(out->full_name, out->family, sizeof(out->full_name));
        strlcpy(out->version, "PSF2", sizeof(out->version));
        ciel_close(fd);
        return 0;
    }

    /* Check TrueType / OpenType sfnt */
    unsigned sfnt = be32(hdr);
    if (sfnt != 0x00010000u && sfnt != 0x4F54544Fu /* OTTO */) {
        ciel_close(fd);
        return CIEL_ERR_UNSUPPORTED;
    }
    out->format = (sfnt == 0x00010000u) ? CIEL_FONT_FMT_TTF : CIEL_FONT_FMT_OTF;
    unsigned ntables = be16(hdr + 4);
    if (ntables > 128) {
        ciel_close(fd);
        return CIEL_ERR_INVALID;
    }

    unsigned name_at = 0, name_sz = 0;
    unsigned head_at = 0, head_sz = 0;
    unsigned maxp_at = 0, maxp_sz = 0;
    unsigned post_at = 0, post_sz = 0;
    bool has_hhea = false, has_cmap = false, has_loca = false, has_glyf = false;

    for (unsigned i = 0; i < ntables; i++) {
        uint8_t rec[16];
        if (!read_at(fd, 12 + i * 16, rec, 16))
            break;
        unsigned at = be32(rec + 8), sz = be32(rec + 12);
        if (at > bytes || sz > bytes - at)
            continue;
        if (!memcmp(rec, "name", 4)) { name_at = at; name_sz = sz; }
        else if (!memcmp(rec, "head", 4)) { head_at = at; head_sz = sz; }
        else if (!memcmp(rec, "maxp", 4)) { maxp_at = at; maxp_sz = sz; }
        else if (!memcmp(rec, "post", 4)) { post_at = at; post_sz = sz; }
        else if (!memcmp(rec, "hhea", 4)) has_hhea = (sz >= 36);
        else if (!memcmp(rec, "cmap", 4)) has_cmap = (sz >= 4);
        else if (!memcmp(rec, "loca", 4)) has_loca = (sz >= 4);
        else if (!memcmp(rec, "glyf", 4)) has_glyf = (sz > 0);
    }

    if (head_sz >= 54 && read_at(fd, head_at + 18, hdr, 2))
        out->units_per_em = be16(hdr);
    if (maxp_sz >= 6 && read_at(fd, maxp_at + 4, hdr, 2))
        out->glyphs = be16(hdr);
    if (post_sz >= 16 && read_at(fd, post_at + 12, hdr, 4))
        out->is_mono = be32(hdr) != 0;
    if (name_sz >= 6)
        parse_name_table(fd, name_at, name_sz, out);

    if (!out->family[0])
        fallback_name_from_file(out->filename, out->family, sizeof(out->family));
    if (!out->style[0])
        strlcpy(out->style, "Regular", sizeof(out->style));
    if (!out->full_name[0])
        strlcpy(out->full_name, out->family, sizeof(out->full_name));

    out->supported = (out->format == CIEL_FONT_FMT_TTF &&
                      head_sz >= 54 && maxp_sz >= 6 &&
                      has_hhea && has_cmap && has_loca && has_glyf) ? 1u : 0u;
    ciel_close(fd);
    return 0;
}

static void scan_dir(const char *dir, unsigned scope,
                     ciel_font_info_t *out, unsigned max_entries, unsigned *count)
{
    int dfd = ciel_opendir(dir);
    if (dfd < 0)
        return;
    ciel_dirent_t ent;
    while (*count < max_entries && ciel_readdir(dfd, &ent) > 0) {
        if (ent.type != CIEL_DIRENT_FILE || !is_font_filename(ent.name))
            continue;
        char full[512];
        if (ciel_path_join(dir, ent.name, full, sizeof(full)) != 0)
            continue;
        ciel_font_info_t info;
        if (ciel_font_probe(full, &info) != 0)
            continue;
        info.scope = scope;
        out[(*count)++] = info;
    }
    ciel_close(dfd);
}

unsigned ciel_font_scan(ciel_font_info_t *out, unsigned max_entries)
{
    if (!out || !max_entries)
        return 0;
    unsigned count = 0;
    char dir[512];
    if (!ciel_path(CIEL_PATH_FONTS, NULL, dir, sizeof(dir)))
        scan_dir(dir, CIEL_FONT_SCOPE_SYSTEM, out, max_entries, &count);
    if (!ciel_path(CIEL_PATH_GLOBAL_FONTS, NULL, dir, sizeof(dir)))
        scan_dir(dir, CIEL_FONT_SCOPE_GLOBAL, out, max_entries, &count);
    if (!ciel_path(CIEL_PATH_USER_FONTS, NULL, dir, sizeof(dir)))
        scan_dir(dir, CIEL_FONT_SCOPE_USER, out, max_entries, &count);

    for (unsigned i = 1; i < count; i++) {
        ciel_font_info_t key = out[i];
        unsigned j = i;
        while (j > 0 && ci_cmp(out[j - 1].full_name, key.full_name) > 0) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = key;
    }
    return count;
}

int ciel_font_check_installed(const char *src_path, ciel_font_info_t *match_out)
{
    ciel_font_info_t probe;
    if (ciel_font_probe(src_path, &probe) != 0)
        return CIEL_FONT_SCOPE_EXTERNAL;
    if (probe.scope != CIEL_FONT_SCOPE_EXTERNAL) {
        if (match_out)
            *match_out = probe;
        return (int)probe.scope;
    }
    static ciel_font_info_t list[64];
    unsigned n = ciel_font_scan(list, 64);
    for (unsigned i = 0; i < n; i++) {
        bool same_file = ci_cmp(list[i].filename, probe.filename) == 0;
        bool same_face = probe.family[0] && ci_cmp(list[i].family, probe.family) == 0 &&
                         ci_cmp(list[i].style, probe.style) == 0;
        if (same_file || same_face) {
            if (match_out)
                *match_out = list[i];
            return (int)list[i].scope;
        }
    }
    return CIEL_FONT_SCOPE_EXTERNAL;
}

int ciel_font_install(const char *src_path, int system_wide,
                      char *installed_path, size_t out_size)
{
    ciel_font_info_t probe;
    int r = ciel_font_probe(src_path, &probe);
    if (r != 0)
        return r;
    char dir[512];
    if (ciel_path(system_wide ? CIEL_PATH_GLOBAL_FONTS : CIEL_PATH_USER_FONTS,
                  NULL, dir, sizeof(dir)) != 0)
        return CIEL_ERR_INVALID;
    ciel_mkdir(dir);

    char dst[512];
    if (ciel_path_join(dir, probe.filename, dst, sizeof(dst)) != 0)
        return CIEL_ERR_NAME_TOO_LONG;
    if (!strcmp(src_path, dst)) {
        if (installed_path && out_size)
            strlcpy(installed_path, dst, out_size);
        return 0;
    }

    int in_fd = ciel_open(src_path);
    if (in_fd < 0)
        return in_fd;
    int out_fd = ciel_open_flags(dst, CIEL_O_WRONLY | CIEL_O_CREAT | CIEL_O_TRUNC);
    if (out_fd < 0) {
        ciel_close(in_fd);
        return out_fd;
    }

    uint8_t buf[4096];
    int err = 0;
    for (;;) {
        int n = ciel_read(in_fd, buf, sizeof(buf));
        if (n < 0) {
            err = n;
            break;
        }
        if (n == 0)
            break;
        int written = 0;
        while (written < n) {
            int w = ciel_write(out_fd, buf + written, (unsigned)(n - written));
            if (w <= 0) {
                err = w < 0 ? w : CIEL_ERR_IO;
                break;
            }
            written += w;
        }
        if (err)
            break;
    }
    ciel_close(in_fd);
    ciel_close(out_fd);
    if (err) {
        ciel_unlink(dst);
        return err;
    }
    if (installed_path && out_size)
        strlcpy(installed_path, dst, out_size);
    return 0;
}

int ciel_font_uninstall(const char *path)
{
    if (!path || !*path)
        return CIEL_ERR_INVALID;
    unsigned scope = scope_from_path(path);
    if (scope == CIEL_FONT_SCOPE_SYSTEM)
        return CIEL_ERR_ACCESS;
    if (scope != CIEL_FONT_SCOPE_GLOBAL && scope != CIEL_FONT_SCOPE_USER)
        return CIEL_ERR_INVALID;

    char current[512];
    if (ciel_font_get_mono(current, sizeof(current)) == 0 && !strcmp(current, path))
        ciel_font_set_mono("");

    return ciel_unlink(path);
}

int ciel_font_get_mono(char *path, size_t size)
{
    if (!path || !size)
        return CIEL_ERR_INVALID;
    path[0] = 0;
    char conf[512];
    if (ciel_path(CIEL_PATH_USER_CONFIG, "fonts.conf", conf, sizeof(conf)) != 0)
        return CIEL_ERR_NOT_FOUND;
    int fd = ciel_open(conf);
    if (fd < 0)
        return fd;
    char buf[640];
    int n = ciel_read(fd, buf, sizeof(buf) - 1);
    ciel_close(fd);
    if (n <= 0)
        return CIEL_ERR_NOT_FOUND;
    buf[n] = 0;
    char *p = buf;
    while (*p) {
        char *eol = strchr(p, '\n');
        if (eol)
            *eol = 0;
        if (!strncmp(p, "mono=", 5)) {
            strlcpy(path, p + 5, size);
            return path[0] ? 0 : CIEL_ERR_NOT_FOUND;
        }
        if (!eol)
            break;
        p = eol + 1;
    }
    return CIEL_ERR_NOT_FOUND;
}

int ciel_font_set_mono(const char *path)
{
    char conf_dir[512], conf[512];
    if (ciel_path(CIEL_PATH_USER_CONFIG, NULL, conf_dir, sizeof(conf_dir)) != 0)
        return CIEL_ERR_INVALID;
    ciel_mkdir(conf_dir);
    if (ciel_path(CIEL_PATH_USER_CONFIG, "fonts.conf", conf, sizeof(conf)) != 0)
        return CIEL_ERR_INVALID;
    int fd = ciel_open_flags(conf, CIEL_O_WRONLY | CIEL_O_CREAT | CIEL_O_TRUNC);
    if (fd < 0)
        return fd;
    char line[544];
    size_t pos = strlcpy(line, "mono=", sizeof(line));
    if (path && *path && pos < sizeof(line))
        pos += strlcpy(line + pos, path, sizeof(line) - pos);
    if (pos < sizeof(line))
        strlcpy(line + pos, "\n", sizeof(line) - pos);
    int w = ciel_write(fd, line, (unsigned)strlen(line));
    ciel_close(fd);
    font_monospace_reload();
    return w > 0 ? 0 : CIEL_ERR_IO;
}
