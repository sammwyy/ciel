#include "network.h"
#include <ciel/api.h>
#include <ciel/apps.h>
#include <ciel/file_dialog.h>
#include <ciel/http.h>
#include <ciel/msgbox.h>
#include <ciel/settings.h>
#include <ciel/string.h>
#include <ciel/tls_client.h>
#include <stdlib.h>

enum {
    CERT_CAP = 192,
    CERT_FILTER_ALL = 0,
    CERT_FILTER_BUILTIN = 1,
    CERT_FILTER_INSTALLED = 2,
};

typedef struct {
    char subject[72];
    char path[160];
    char fp[65];
    uint16_t builtin_idx;
    uint8_t source;
    uint8_t disabled;
} cert_row_t;

static ciel_net_settings_t net_cfg;
static ciel_dns_cache_t dns_cache;
static ciel_http_proxy_t proxy_cfg;
static unsigned net_request;
static char status_msg[96];

/* IP & DNS fields: 0=IP, 1=Mask, 2=Gateway, 3=DNS1, 4=DNS2 */
static char ip_fields[5][24];
static ciel_input_edit_t ip_edits[5];
static int ip_focus = -1;

/* DNS Cache test lookup field */
static char lookup_host[64] = "example.com";
static ciel_input_edit_t lookup_edit;
static bool lookup_focus;
static int cache_scroll;

/* Proxy fields: 0=HTTP, 1=HTTPS, 2=Bypass */
static ciel_input_edit_t proxy_edits[3];
static int proxy_focus = -1;

/* Certificate store state (allocated on demand) */
static cert_row_t *certs;
static int cert_count;
static int cert_filter;
static int cert_sel;
static int cert_scroll;
static bool certs_loaded;
static ciel_tls_cert_info_t cert_detail;
static bool cert_detail_valid;
static ciel_file_portal_t cert_picker;
static int cert_install_system;

static void set_status(const char *msg)
{
    ciel_strlcpy(status_msg, msg ? msg : "", sizeof(status_msg));
}

const char *network_settings_status(void)
{
    return status_msg;
}

static void ip_text(uint32_t addr, char out[16])
{
    char *p = out;
    for (int i = 3; i >= 0; i--) {
        unsigned v = (addr >> (i * 8)) & 255u;
        if (v >= 100) *p++ = (char)('0' + v / 100);
        if (v >= 10)  *p++ = (char)('0' + (v / 10) % 10);
        *p++ = (char)('0' + v % 10);
        if (i) *p++ = '.';
    }
    *p = 0;
}

static bool parse_ip(const char *s, uint32_t *out)
{
    uint32_t addr = 0;
    for (int i = 0; i < 4; i++) {
        if (*s < '0' || *s > '9')
            return false;
        unsigned v = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (unsigned)(*s++ - '0');
            if (v > 255)
                return false;
        }
        addr = (addr << 8) | v;
        if (i < 3 && *s++ != '.')
            return false;
    }
    if (*s)
        return false;
    *out = addr;
    return true;
}

static void format_dns_addr(const ciel_dns_entry_t *e, char out[40])
{
    if (e->type == 1) {
        uint32_t v = ((uint32_t)e->address[0] << 24) | ((uint32_t)e->address[1] << 16) |
                     ((uint32_t)e->address[2] << 8) | e->address[3];
        ip_text(v, out);
        return;
    }
    static const char hd[] = "0123456789abcdef";
    unsigned p = 0;
    for (unsigned i = 0; i < 16; i += 2) {
        if (i) out[p++] = ':';
        out[p++] = hd[e->address[i] >> 4];
        out[p++] = hd[e->address[i] & 15];
        out[p++] = hd[e->address[i + 1] >> 4];
        out[p++] = hd[e->address[i + 1] & 15];
    }
    out[p] = 0;
}

static void refresh_net(void)
{
    ciel_ioctl(0, CIEL_IOCTL_NET_GET, (unsigned)(uintptr_t)&net_cfg);
    ciel_ioctl(0, CIEL_IOCTL_NET_DNS_CACHE, (unsigned)(uintptr_t)&dns_cache);
}

static void sync_ip_fields(void)
{
    ip_text(net_cfg.address, ip_fields[0]);
    ip_text(net_cfg.netmask, ip_fields[1]);
    ip_text(net_cfg.gateway, ip_fields[2]);
    ip_text(net_cfg.dns, ip_fields[3]);
    if (net_cfg.dns2)
        ip_text(net_cfg.dns2, ip_fields[4]);
    else
        ip_fields[4][0] = 0;
    for (int i = 0; i < 5; i++)
        ip_edits[i] = (ciel_input_edit_t){0};
}

static bool has_cert_ext(const char *name)
{
    size_t n = strlen(name);
    if (n < 5)
        return false;
    const char *e = name + n - 4;
    return (!strcmp(e, ".pem") || !strcmp(e, ".crt") ||
            !strcmp(e, ".PEM") || !strcmp(e, ".CRT"));
}

static void scan_cert_dir(const char *dir, unsigned source, bool skip_bundle)
{
    int dfd = ciel_opendir(dir);
    if (dfd < 0)
        return;
    ciel_dirent_t ent;
    while (cert_count < CERT_CAP && ciel_readdir(dfd, &ent) == 1) {
        if (ent.type != CIEL_DIRENT_FILE || !has_cert_ext(ent.name))
            continue;
        if (skip_bundle && !strcmp(ent.name, "mozilla-roots.pem"))
            continue;
        char full[CIEL_PATH_MAX];
        if (ciel_path_join(dir, ent.name, full, sizeof(full)))
            continue;
        ciel_tls_cert_info_t info;
        if (ciel_tls_cert_file_info(full, source, &info) != 0)
            continue;
        cert_row_t *r = &certs[cert_count++];
        memset(r, 0, sizeof(*r));
        ciel_strlcpy(r->subject, info.subject[0] ? info.subject : ent.name, sizeof(r->subject));
        ciel_strlcpy(r->path, full, sizeof(r->path));
        ciel_strlcpy(r->fp, info.fingerprint, sizeof(r->fp));
        r->source = (uint8_t)source;
        r->disabled = (uint8_t)info.disabled;
    }
    ciel_close(dfd);
}

static int cert_visible_count(void)
{
    int n = 0;
    for (int i = 0; i < cert_count; i++) {
        if (cert_filter == CERT_FILTER_BUILTIN && certs[i].source != CIEL_CERT_BUILTIN)
            continue;
        if (cert_filter == CERT_FILTER_INSTALLED && certs[i].source == CIEL_CERT_BUILTIN)
            continue;
        n++;
    }
    return n;
}

static int cert_visible_at(int pos)
{
    int n = 0;
    for (int i = 0; i < cert_count; i++) {
        if (cert_filter == CERT_FILTER_BUILTIN && certs[i].source != CIEL_CERT_BUILTIN)
            continue;
        if (cert_filter == CERT_FILTER_INSTALLED && certs[i].source == CIEL_CERT_BUILTIN)
            continue;
        if (n == pos)
            return i;
        n++;
    }
    return -1;
}

static void load_selected_cert_detail(void)
{
    cert_detail_valid = false;
    int idx = cert_visible_at(cert_sel);
    if (idx < 0 || idx >= cert_count)
        return;
    cert_row_t *r = &certs[idx];
    int rc = (r->source == CIEL_CERT_BUILTIN)
                 ? ciel_tls_cert_builtin_info(r->builtin_idx, &cert_detail)
                 : ciel_tls_cert_file_info(r->path, r->source, &cert_detail);
    if (rc == 0) {
        r->disabled = (uint8_t)cert_detail.disabled;
        cert_detail_valid = true;
    }
}

static void load_certs(void)
{
    if (!certs) {
        certs = calloc(CERT_CAP, sizeof(*certs));
        if (!certs)
            return;
    }
    cert_count = 0;
    char dir[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_PATH_USER_CERTS, NULL, dir, sizeof(dir)))
        scan_cert_dir(dir, CIEL_CERT_USER, false);
    if (!ciel_path(CIEL_PATH_GLOBAL_CERTS, NULL, dir, sizeof(dir)))
        scan_cert_dir(dir, CIEL_CERT_SYSTEM, false);
    if (!ciel_path(CIEL_PATH_CERTS, NULL, dir, sizeof(dir)))
        scan_cert_dir(dir, CIEL_CERT_SYSTEM, true);
    unsigned builtins = ciel_tls_cert_builtin_count();
    for (unsigned i = 0; i < builtins && cert_count < CERT_CAP; i++) {
        ciel_tls_cert_info_t info;
        if (ciel_tls_cert_builtin_info(i, &info) != 0)
            continue;
        cert_row_t *r = &certs[cert_count++];
        memset(r, 0, sizeof(*r));
        ciel_strlcpy(r->subject, info.subject, sizeof(r->subject));
        ciel_strlcpy(r->path, "/system/certs/mozilla-roots.pem", sizeof(r->path));
        ciel_strlcpy(r->fp, info.fingerprint, sizeof(r->fp));
        r->builtin_idx = (uint16_t)i;
        r->source = CIEL_CERT_BUILTIN;
        r->disabled = (uint8_t)info.disabled;
    }
    certs_loaded = true;
    int vis = cert_visible_count();
    if (cert_sel >= vis)
        cert_sel = vis > 0 ? vis - 1 : 0;
    if (cert_scroll > cert_sel)
        cert_scroll = cert_sel;
    load_selected_cert_detail();
}

void network_settings_load(void)
{
    status_msg[0] = 0;
    net_request = 0;
    ip_focus = -1;
    proxy_focus = -1;
    lookup_focus = false;
    cache_scroll = 0;
    cert_filter = CERT_FILTER_ALL;
    cert_sel = 0;
    cert_scroll = 0;
    certs_loaded = false;
    cert_detail_valid = false;
    refresh_net();
    sync_ip_fields();
    ciel_http_proxy_load(&proxy_cfg);
    for (int i = 0; i < 3; i++)
        proxy_edits[i] = (ciel_input_edit_t){0};
    lookup_edit = (ciel_input_edit_t){0};
}

void network_settings_close(void)
{
    if (cert_picker.pid)
        ciel_portal_cancel(&cert_picker);
    free(certs);
    certs = NULL;
    cert_count = 0;
    certs_loaded = false;
    cert_detail_valid = false;
}

void network_settings_tab(int tab)
{
    ip_focus = -1;
    proxy_focus = -1;
    lookup_focus = false;
    if (tab == NET_TAB_STATUS || tab == NET_TAB_CACHE)
        refresh_net();
    else if (tab == NET_TAB_CERTS && !certs_loaded)
        load_certs();
}

static void start_async(ciel_widget_view_t *ui, unsigned req)
{
    if (net_request)
        return;
    if (ciel_gui_timer(ui->handle, 100) < 0 || ciel_ioctl(0, CIEL_IOCTL_NET_START, req) < 0) {
        ciel_gui_timer(ui->handle, 0);
        set_status("Network adapter unavailable");
        return;
    }
    net_request = req;
    set_status(req == CIEL_IOCTL_NET_DHCP ? "Requesting DHCP lease..." : "Running DNS & gateway check...");
}

void network_settings_timer(ciel_widget_view_t *ui)
{
    if (!net_request)
        return;
    int result = ciel_ioctl(0, CIEL_IOCTL_NET_POLL, 0);
    if (result == CIEL_AGAIN)
        return;
    ciel_gui_timer(ui->handle, 0);
    unsigned req = net_request;
    net_request = 0;
    if (req == CIEL_IOCTL_NET_DNS) {
        set_status(result == 3 ? "DNS OK, gateway ping OK" :
                   result == 1 ? "DNS OK, gateway ping failed" :
                   result == 2 ? "DNS failed, gateway ping OK" : "DNS and gateway ping failed");
        refresh_net();
    } else if (result < 0) {
        set_status("DHCP request failed");
    } else {
        set_status("DHCP lease acquired");
        refresh_net();
        sync_ip_fields();
    }
}

static void apply_ip_and_dns(void)
{
    ciel_net_settings_t s = net_cfg;
    uint32_t *vals[4] = {&s.address, &s.netmask, &s.gateway, &s.dns};
    for (int i = 0; i < 4; i++) {
        if (!parse_ip(ip_fields[i], vals[i])) {
            set_status("Invalid IPv4 address");
            return;
        }
    }
    s.dns2 = 0;
    if (ip_fields[4][0] && !parse_ip(ip_fields[4], &s.dns2)) {
        set_status("Invalid secondary DNS address");
        return;
    }
    if (ciel_ioctl(0, CIEL_IOCTL_NET_MANUAL, (unsigned)(uintptr_t)&s) < 0) {
        set_status("Network unavailable or invalid netmask");
        return;
    }
    refresh_net();
    sync_ip_fields();
    set_status("IPv4 and DNS settings applied");
}

static void apply_dns_only(void)
{
    ciel_dns_servers_t d = {0, 0};
    if (!parse_ip(ip_fields[3], &d.dns1)) {
        set_status("Invalid primary DNS address");
        return;
    }
    if (ip_fields[4][0] && !parse_ip(ip_fields[4], &d.dns2)) {
        set_status("Invalid secondary DNS address");
        return;
    }
    if (ciel_ioctl(0, CIEL_IOCTL_NET_DNS_SET, (unsigned)(uintptr_t)&d) < 0) {
        set_status("Could not update DNS servers");
        return;
    }
    refresh_net();
    sync_ip_fields();
    set_status("DNS servers applied (cache flushed)");
}

static void row_kv(ciel_canvas_t *c, int x, int y, int w, const char *k, const char *v, uint32_t vc)
{
    const ciel_gui_theme_t *t = c->theme;
    ciel_canvas_text(c, x, y, 120, k, t->muted);
    ciel_canvas_text(c, x + 124, y, w - 124, v, vc);
}

static void paint_status(ciel_canvas_t *c, int w, int h)
{
    (void)h;
    const ciel_gui_theme_t *t = c->theme;
    int x = 22, cw = w - 44;
    ciel_canvas_icon(c, "connections", x, 50, 32);
    const font_t *saved = c->font;
    c->font = font_ui_bold();
    ciel_canvas_text(c, x + 42, 50, cw - 42,
                     net_cfg.available ? (net_cfg.configured ? "Connected" : "Adapter ready (offline)")
                                       : "Adapter unavailable",
                     net_cfg.available ? t->foreground : t->danger);
    c->font = saved;
    ciel_canvas_text(c, x + 42, 68, cw - 42,
                     net_cfg.configured ? "IPv4 interface configured" : "Run DHCP or configure manually",
                     t->muted);

    /* Info box */
    ciel_canvas_fill(c, x, 96, cw, 200, t->surface);
    ciel_canvas_frame(c, x, 96, cw, 200, t->border);
    char buf[96], b2[24];
    ip_text(net_cfg.address, buf);
    row_kv(c, x + 12, 108, cw - 24, "IPv4 Address", net_cfg.configured ? buf : "Not configured", t->foreground);
    ip_text(net_cfg.netmask, buf);
    row_kv(c, x + 12, 130, cw - 24, "Subnet Mask", net_cfg.configured ? buf : "-", t->foreground);
    ip_text(net_cfg.gateway, buf);
    row_kv(c, x + 12, 152, cw - 24, "Gateway", net_cfg.configured ? buf : "-", t->foreground);
    ip_text(net_cfg.dns, buf);
    row_kv(c, x + 12, 174, cw - 24, "Primary DNS", net_cfg.dns ? buf : "Auto / IPv6", t->foreground);
    ip_text(net_cfg.dns2, buf);
    row_kv(c, x + 12, 196, cw - 24, "Secondary DNS", net_cfg.dns2 ? buf : "None", t->foreground);

    if (proxy_cfg.enabled && (proxy_cfg.http_proxy[0] || proxy_cfg.https_proxy[0])) {
        ciel_strlcpy(buf, proxy_cfg.http_proxy[0] ? proxy_cfg.http_proxy : proxy_cfg.https_proxy, sizeof(buf));
        row_kv(c, x + 12, 218, cw - 24, "Proxy", buf, t->accent);
    } else {
        row_kv(c, x + 12, 218, cw - 24, "Proxy", "Direct connection", t->foreground);
    }

    char n1[12], n2[12], n3[12], n4[12];
    ciel_u32(n1, dns_cache.count);
    ciel_u32(n2, dns_cache.capacity);
    ciel_u32(n3, dns_cache.hits);
    ciel_u32(n4, dns_cache.misses);
    unsigned p = 0;
    p += ciel_strlcpy(buf + p, n1, sizeof(buf) - p);
    p += ciel_strlcpy(buf + p, " / ", sizeof(buf) - p);
    p += ciel_strlcpy(buf + p, n2, sizeof(buf) - p);
    p += ciel_strlcpy(buf + p, " entries (", sizeof(buf) - p);
    p += ciel_strlcpy(buf + p, n3, sizeof(buf) - p);
    p += ciel_strlcpy(buf + p, " hits, ", sizeof(buf) - p);
    p += ciel_strlcpy(buf + p, n4, sizeof(buf) - p);
    ciel_strlcpy(buf + p, " misses)", sizeof(buf) - p);
    row_kv(c, x + 12, 240, cw - 24, "DNS Cache", buf, t->foreground);

    ciel_u32(b2, ciel_tls_cert_builtin_count());
    p = 0;
    p += ciel_strlcpy(buf + p, b2, sizeof(buf) - p);
    ciel_strlcpy(buf + p, " built-in CAs (/system/certs, ~/.certs)", sizeof(buf) - p);
    row_kv(c, x + 12, 262, cw - 24, "Trust Store", buf, t->foreground);

    int by = 310;
    ciel_canvas_button(c, x, by, 114, 28, "Renew DHCP", false);
    ciel_canvas_button(c, x + 122, by, 134, 28, "Run Diagnostics", false);
    ciel_canvas_button(c, x + 264, by, 88, 28, "Refresh", false);
}

static ciel_box_t ip_box(int w, int idx)
{
    return (ciel_box_t){140, 96 + idx * 36, w - 162, 26};
}

static void paint_ip_dns(ciel_canvas_t *c, int w, int h)
{
    (void)h;
    const ciel_gui_theme_t *t = c->theme;
    int x = 22;
    ciel_canvas_text(c, x, 56, 98, "DNS presets:", t->muted);
    ciel_canvas_button(c, 122, 52, 92, 26, "Cloudflare", false);
    ciel_canvas_button(c, 220, 52, 82, 26, "Google", false);
    ciel_canvas_button(c, 308, 52, 82, 26, "Quad9", false);
    ciel_canvas_button(c, 396, 52, 82, 26, "DHCP", false);

    static const char *const labels[5] = {
        "IPv4 Address", "Subnet Mask", "Gateway", "Primary DNS", "Secondary DNS"
    };
    for (int i = 0; i < 5; i++) {
        ciel_box_t b = ip_box(w, i);
        ciel_canvas_text(c, x, b.y + 5, 112, labels[i], t->foreground);
        ciel_canvas_input(c, b, ip_fields[i], &ip_edits[i], ip_focus == i);
    }

    int by = 286;
    ciel_canvas_button(c, x, by, 126, 28, "Apply IP & DNS", true);
    ciel_canvas_button(c, x + 134, by, 124, 28, "Apply DNS Only", false);
    ciel_canvas_button(c, x + 266, by, 98, 28, "Auto DHCP", false);

    ciel_canvas_text(c, x, 326, w - 44,
                     "Apply DNS Only keeps your active DHCP IP lease and flushes DNS cache.",
                     t->muted);
}

static ciel_box_t lookup_box(int w)
{
    return (ciel_box_t){84, 302, w - 196, 26};
}

static void paint_dns_cache(ciel_canvas_t *c, int w, int h)
{
    (void)h;
    const ciel_gui_theme_t *t = c->theme;
    int x = 22, cw = w - 44;

    char hdr[128], n1[12], n2[12], n3[12], n4[12];
    ciel_u32(n1, dns_cache.count);
    ciel_u32(n2, dns_cache.capacity);
    ciel_u32(n3, dns_cache.hits);
    ciel_u32(n4, dns_cache.misses);
    unsigned p = 0;
    p += ciel_strlcpy(hdr + p, "Cached: ", sizeof(hdr) - p);
    p += ciel_strlcpy(hdr + p, n1, sizeof(hdr) - p);
    p += ciel_strlcpy(hdr + p, "/", sizeof(hdr) - p);
    p += ciel_strlcpy(hdr + p, n2, sizeof(hdr) - p);
    p += ciel_strlcpy(hdr + p, "   Hits: ", sizeof(hdr) - p);
    p += ciel_strlcpy(hdr + p, n3, sizeof(hdr) - p);
    p += ciel_strlcpy(hdr + p, "   Misses: ", sizeof(hdr) - p);
    ciel_strlcpy(hdr + p, n4, sizeof(hdr) - p);
    ciel_canvas_text(c, x, 54, cw - 170, hdr, t->foreground);
    ciel_canvas_button(c, x + cw - 168, 48, 76, 24, "Refresh", false);
    ciel_canvas_button(c, x + cw - 86, 48, 86, 24, "Flush", false);

    /* Table */
    int ty = 80, th = 210, row_h = 22;
    ciel_canvas_fill(c, x, ty, cw, th, t->surface);
    ciel_canvas_frame(c, x, ty, cw, th, t->border);
    ciel_canvas_fill(c, x + 1, ty + 1, cw - 2, row_h, t->panel);
    ciel_canvas_fill(c, x + 1, ty + row_h, cw - 2, 1, t->border);

    int col_type = x + cw - 210;
    int col_addr = x + cw - 164;
    int col_ttl  = x + cw - 54;
    const font_t *saved = c->font;
    c->font = font_ui_bold();
    ciel_canvas_text(c, x + 8, ty + 4, col_type - x - 12, "Hostname", t->muted);
    ciel_canvas_text(c, col_type, ty + 4, 42, "Type", t->muted);
    ciel_canvas_text(c, col_addr, ty + 4, 106, "Address", t->muted);
    ciel_canvas_text(c, col_ttl, ty + 4, 46, "TTL", t->muted);
    c->font = saved;

    int visible = (th - row_h - 4) / row_h;
    if (dns_cache.count == 0) {
        ciel_canvas_text(c, x + 12, ty + 44, cw - 24,
                         "No cached DNS records. Resolve a hostname below to test.", t->muted);
    } else {
        for (int i = 0; i < visible; i++) {
            int idx = cache_scroll + i;
            if (idx >= (int)dns_cache.count)
                break;
            int ry = ty + row_h + 2 + i * row_h;
            if (i & 1)
                ciel_canvas_fill(c, x + 1, ry, cw - 2, row_h, t->background);
            const ciel_dns_entry_t *e = &dns_cache.entries[idx];
            char addr[40], ttl[16];
            format_dns_addr(e, addr);
            ciel_u32(ttl, e->ttl_sec);
            unsigned tl = (unsigned)strlen(ttl);
            if (tl + 1 < sizeof(ttl)) { ttl[tl] = 's'; ttl[tl + 1] = 0; }
            ciel_canvas_text(c, x + 8, ry + 3, col_type - x - 12, e->name, t->foreground);
            ciel_canvas_text(c, col_type, ry + 3, 42, e->type == 28 ? "AAAA" : "A", t->accent);
            ciel_canvas_text(c, col_addr, ry + 3, 106, addr, t->foreground);
            ciel_canvas_text(c, col_ttl, ry + 3, 46, ttl, t->muted);
        }
    }

    ciel_canvas_text(c, x, 307, 58, "Lookup:", t->foreground);
    ciel_canvas_input(c, lookup_box(w), lookup_host, &lookup_edit, lookup_focus);
    ciel_canvas_button(c, w - 104, 302, 82, 26, "Resolve", true);
}

static ciel_box_t proxy_box(int w, int idx)
{
    return (ciel_box_t){138, 98 + idx * 42, w - 160, 26};
}

static void paint_proxy(ciel_canvas_t *c, int w, int h)
{
    (void)h;
    const ciel_gui_theme_t *t = c->theme;
    int x = 22, cw = w - 44;
    ciel_canvas_checkbox(c, x, 56, cw, "Use HTTP / HTTPS proxy server", proxy_cfg.enabled, false);

    static const char *const labels[3] = {
        "HTTP Proxy", "HTTPS Proxy", "Bypass list"
    };
    char *vals[3] = {proxy_cfg.http_proxy, proxy_cfg.https_proxy, proxy_cfg.bypass};
    for (int i = 0; i < 3; i++) {
        ciel_box_t b = proxy_box(w, i);
        ciel_canvas_text(c, x, b.y + 5, 110, labels[i], t->foreground);
        ciel_canvas_input(c, b, vals[i], &proxy_edits[i], proxy_focus == i);
    }

    ciel_canvas_text(c, x, 228, cw, "Format: host:port (e.g. 127.0.0.1:8080). Leave HTTPS blank to use HTTP.", t->muted);
    ciel_canvas_text(c, x, 248, cw, "Bypass: comma-separated hosts or .domain suffixes (e.g. localhost,.local).", t->muted);
    ciel_canvas_text(c, x, 270, cw, "Saved to ~/.config/network.conf for all HTTP/HTTPS applications.", t->muted);

    ciel_canvas_button(c, x, 302, 112, 28, "Save Proxy", true);
    ciel_canvas_button(c, x + 120, 302, 86, 28, "Clear", false);
}

static void paint_certs(ciel_canvas_t *c, int w, int h)
{
    (void)h;
    const ciel_gui_theme_t *t = c->theme;
    int x = 22, cw = w - 44;

    static const char *const flabels[3] = {"All", "Built-in", "Installed"};
    for (int i = 0; i < 3; i++)
        ciel_canvas_button(c, x + i * 76, 48, 70, 24, flabels[i], cert_filter == i);

    int vis = cert_visible_count();
    int disabled_n = 0;
    for (int i = 0; i < cert_count; i++)
        if (certs[i].disabled)
            disabled_n++;
    char count_txt[64], n1[12], n2[12];
    ciel_u32(n1, (unsigned)vis);
    ciel_u32(n2, (unsigned)disabled_n);
    unsigned p = 0;
    p += ciel_strlcpy(count_txt + p, n1, sizeof(count_txt) - p);
    p += ciel_strlcpy(count_txt + p, " certs", sizeof(count_txt) - p);
    if (disabled_n) {
        p += ciel_strlcpy(count_txt + p, " (", sizeof(count_txt) - p);
        p += ciel_strlcpy(count_txt + p, n2, sizeof(count_txt) - p);
        ciel_strlcpy(count_txt + p, " disabled)", sizeof(count_txt) - p);
    }
    ciel_canvas_text(c, x + 236, 53, cw - 236, count_txt, t->muted);

    /* Certificate list */
    int ly = 78, lh = 148, row_h = 20;
    int rows = (lh - 4) / row_h;
    if (cert_scroll > vis - rows)
        cert_scroll = vis > rows ? vis - rows : 0;
    if (cert_scroll < 0)
        cert_scroll = 0;
    ciel_canvas_fill(c, x, ly, cw, lh, t->surface);
    ciel_canvas_frame(c, x, ly, cw, lh, t->border);

    int sb_w = vis > rows ? 12 : 0;
    int inner_w = cw - 2 - sb_w;
    if (vis == 0) {
        ciel_canvas_text(c, x + 10, ly + 16, inner_w - 16,
                         "No certificates in this category. Use Install to add a PEM/CRT CA.", t->muted);
    } else {
        for (int i = 0; i < rows; i++) {
            int vpos = cert_scroll + i;
            int idx = cert_visible_at(vpos);
            if (idx < 0)
                break;
            int ry = ly + 2 + i * row_h;
            bool sel = (vpos == cert_sel);
            if (sel)
                ciel_canvas_selection(c, (ciel_box_t){x + 1, ry, inner_w, row_h});
            else if (i & 1)
                ciel_canvas_fill(c, x + 1, ry, inner_w, row_h, t->background);
            const cert_row_t *r = &certs[idx];
            const char *tag = r->disabled ? "Disabled" :
                              r->source == CIEL_CERT_USER ? "User" :
                              r->source == CIEL_CERT_SYSTEM ? "System" : "Built-in";
            uint32_t fg = sel ? t->accent_text : r->disabled ? t->muted : t->foreground;
            uint32_t tfg = sel ? t->accent_text : r->disabled ? t->danger : t->muted;
            ciel_canvas_text(c, x + 8, ry + 2, inner_w - 76, r->subject, fg);
            ciel_canvas_text(c, x + inner_w - 64, ry + 2, 60, tag, tfg);
        }
    }
    if (sb_w) {
        int sbx = x + cw - sb_w - 1;
        ciel_canvas_fill(c, sbx, ly + 1, sb_w, lh - 2, t->panel);
        ciel_canvas_fill(c, sbx, ly + 1, 1, lh - 2, t->border);
        int track = lh - 6;
        int thumb_h = rows * track / vis;
        if (thumb_h < 18) thumb_h = 18;
        int max_sc = vis - rows;
        int thumb_y = ly + 3 + (max_sc > 0 ? cert_scroll * (track - thumb_h) / max_sc : 0);
        ciel_canvas_fill(c, sbx + 2, thumb_y, sb_w - 4, thumb_h, t->accent);
    }

    /* Details box */
    int dy = 232, dh = 86;
    ciel_canvas_fill(c, x, dy, cw, dh, t->surface);
    ciel_canvas_frame(c, x, dy, cw, dh, t->border);
    if (cert_detail_valid) {
        char line[128];
        unsigned lp = 0;
        lp += ciel_strlcpy(line + lp, "Subject: ", sizeof(line) - lp);
        ciel_strlcpy(line + lp, cert_detail.subject, sizeof(line) - lp);
        ciel_canvas_text(c, x + 8, dy + 6, cw - 16, line, t->foreground);

        lp = 0;
        lp += ciel_strlcpy(line + lp, "Valid: ", sizeof(line) - lp);
        lp += ciel_strlcpy(line + lp, cert_detail.valid_from, sizeof(line) - lp);
        lp += ciel_strlcpy(line + lp, " to ", sizeof(line) - lp);
        lp += ciel_strlcpy(line + lp, cert_detail.valid_to, sizeof(line) - lp);
        lp += ciel_strlcpy(line + lp, "   File: ", sizeof(line) - lp);
        ciel_strlcpy(line + lp, cert_detail.filename, sizeof(line) - lp);
        ciel_canvas_text(c, x + 8, dy + 25, cw - 16, line, t->muted);

        lp = 0;
        lp += ciel_strlcpy(line + lp, "Issuer: ", sizeof(line) - lp);
        ciel_strlcpy(line + lp, cert_detail.issuer, sizeof(line) - lp);
        ciel_canvas_text(c, x + 8, dy + 44, cw - 16, line, t->muted);

        lp = 0;
        lp += ciel_strlcpy(line + lp, "SHA-256: ", sizeof(line) - lp);
        for (int i = 0; i < 40 && cert_detail.fingerprint[i] && lp + 4 < sizeof(line); i++)
            line[lp++] = cert_detail.fingerprint[i];
        if (cert_detail.fingerprint[40]) {
            line[lp++] = '.';
            line[lp++] = '.';
            line[lp++] = '.';
        }
        line[lp] = 0;
        ciel_canvas_text(c, x + 8, dy + 63, cw - 16, line, t->muted);
    } else {
        ciel_canvas_text(c, x + 10, dy + 32, cw - 20, "Select a certificate to inspect.", t->muted);
    }

    /* Action buttons */
    int by = 326;
    int idx = cert_visible_at(cert_sel);
    bool has_sel = idx >= 0;
    bool removable = has_sel && certs[idx].source != CIEL_CERT_BUILTIN;
    const char *tog = (has_sel && certs[idx].disabled) ? "Enable" : "Disable";
    ciel_canvas_button(c, x, by, 98, 26, "Install User...", false);
    ciel_canvas_button(c, x + 104, by, 108, 26, "Install Sys...", false);
    ciel_canvas_button(c, x + 218, by, 62, 26, "View", false);
    ciel_canvas_button(c, x + 286, by, 76, 26, tog, false);
    if (removable)
        ciel_canvas_button(c, x + 368, by, 80, 26, "Remove", false);
    else {
        ciel_canvas_button(c, x + 368, by, 80, 26, "", false);
        ciel_canvas_text(c, x + 382, by + 5, 56, "Remove", t->border);
    }
}

void network_settings_paint(ciel_canvas_t *c, int w, int h, int page)
{
    switch (page) {
    case NET_TAB_STATUS: paint_status(c, w, h); break;
    case NET_TAB_IP_DNS: paint_ip_dns(c, w, h); break;
    case NET_TAB_CACHE:  paint_dns_cache(c, w, h); break;
    case NET_TAB_PROXY:  paint_proxy(c, w, h); break;
    case NET_TAB_CERTS:  paint_certs(c, w, h); break;
    }
}

static bool hit(int x, int y, int bx, int by, int bw, int bh)
{
    return x >= bx && x < bx + bw && y >= by && y < by + bh;
}

static void run_dns_lookup(void)
{
    if (!lookup_host[0]) {
        set_status("Enter a hostname to resolve");
        return;
    }
    ciel_dns_probe_t probe;
    memset(&probe, 0, sizeof(probe));
    ciel_strlcpy(probe.host, lookup_host, sizeof(probe.host));
    if (ciel_ioctl(0, CIEL_IOCTL_NET_DNS, (unsigned)(uintptr_t)&probe) == 0 && probe.address) {
        char ip[16], msg[96];
        ip_text(probe.address, ip);
        unsigned p = 0;
        p += ciel_strlcpy(msg + p, lookup_host, sizeof(msg) - p);
        p += ciel_strlcpy(msg + p, " -> ", sizeof(msg) - p);
        ciel_strlcpy(msg + p, ip, sizeof(msg) - p);
        set_status(msg);
    } else {
        set_status("DNS lookup failed or timed out");
    }
    refresh_net();
}

static void show_cert_msgbox(void)
{
    int idx = cert_visible_at(cert_sel);
    if (idx < 0 || !cert_detail_valid)
        return;
    char body[512];
    unsigned p = 0;
    const char *src_name = certs[idx].source == CIEL_CERT_USER ? "User (~/.certs)" :
                           certs[idx].source == CIEL_CERT_SYSTEM ? "System (/data/certs)" :
                           "Built-in (/system/certs)";
    const char *parts[] = {
        "Subject: ", cert_detail.subject, "\n",
        "Issuer: ", cert_detail.issuer, "\n",
        "Valid: ", cert_detail.valid_from, " to ", cert_detail.valid_to, "\n",
        "Serial: ", cert_detail.serial[0] ? cert_detail.serial : "-", "\n",
        "Store: ", src_name, cert_detail.disabled ? " [DISABLED]\n" : " [TRUSTED]\n",
        "File: ", certs[idx].path, "\n",
        "SHA-256: ", cert_detail.fingerprint
    };
    for (unsigned i = 0; i < sizeof(parts) / sizeof(*parts); i++)
        p += ciel_strlcpy(body + p, parts[i], sizeof(body) - p);
    ciel_msgbox("Certificate Details", body, CIEL_MB_OK, CIEL_MB_ICON_INFO);
}

static bool handle_cert_picker(void)
{
    if (!cert_picker.pid)
        return false;
    int choice = ciel_portal_poll(&cert_picker);
    if (choice == CIEL_AGAIN)
        return false;
    if (choice == 0) {
        char path[CIEL_PATH_MAX];
        if (ciel_portal_result(&cert_picker, 0, path, sizeof(path)) == 0 && path[0]) {
            char dst[CIEL_PATH_MAX];
            int rc = ciel_tls_cert_install(path, cert_install_system, dst, sizeof(dst));
            if (rc == 0) {
                set_status(cert_install_system ? "CA certificate installed to /data/certs"
                                               : "CA certificate installed to ~/.certs");
                load_certs();
            } else {
                set_status("Invalid PEM/CRT file or not a CA certificate");
            }
        }
    }
    return true;
}

bool network_settings_event(ciel_widget_view_t *ui, ciel_gui_event_t e, int page)
{
    if (cert_picker.pid && e.type == CIEL_GUI_CHILD_EXIT)
        return handle_cert_picker();

    int w = (int)ui->width;
    int x = 22, cw = w - 44;

    /* Scroll wheel on tables */
    if (e.type == CIEL_GUI_MOUSE && (int32_t)e.ch != 0) {
        int delta = (int32_t)e.ch > 0 ? -2 : 2;
        if (page == NET_TAB_CACHE) {
            cache_scroll += delta;
            if (cache_scroll < 0) cache_scroll = 0;
            if (cache_scroll >= (int)dns_cache.count)
                cache_scroll = dns_cache.count > 0 ? (int)dns_cache.count - 1 : 0;
            return true;
        }
        if (page == NET_TAB_CERTS) {
            int vis = cert_visible_count();
            cert_scroll += delta;
            if (cert_scroll < 0) cert_scroll = 0;
            if (cert_scroll > vis - 7) cert_scroll = vis > 7 ? vis - 7 : 0;
            return true;
        }
    }

    if (e.type == CIEL_GUI_MOUSE && (e.code & CIEL_GUI_MOUSE_LEFT)) {
        if (page == NET_TAB_STATUS) {
            if (hit(e.x, e.y, x, 310, 114, 28)) {
                start_async(ui, CIEL_IOCTL_NET_DHCP);
                return true;
            }
            if (hit(e.x, e.y, x + 122, 310, 134, 28)) {
                start_async(ui, CIEL_IOCTL_NET_DNS);
                return true;
            }
            if (hit(e.x, e.y, x + 264, 310, 88, 28)) {
                refresh_net();
                ciel_http_proxy_load(&proxy_cfg);
                set_status("Network status refreshed");
                return true;
            }
            return false;
        }
        if (page == NET_TAB_IP_DNS) {
            ip_focus = -1;
            if (hit(e.x, e.y, 122, 52, 92, 26)) {
                ciel_strlcpy(ip_fields[3], "1.1.1.1", sizeof(ip_fields[3]));
                ciel_strlcpy(ip_fields[4], "1.0.0.1", sizeof(ip_fields[4]));
                set_status("Cloudflare DNS selected — click Apply DNS Only");
                return true;
            }
            if (hit(e.x, e.y, 220, 52, 82, 26)) {
                ciel_strlcpy(ip_fields[3], "8.8.8.8", sizeof(ip_fields[3]));
                ciel_strlcpy(ip_fields[4], "8.8.4.4", sizeof(ip_fields[4]));
                set_status("Google DNS selected — click Apply DNS Only");
                return true;
            }
            if (hit(e.x, e.y, 308, 52, 82, 26)) {
                ciel_strlcpy(ip_fields[3], "9.9.9.9", sizeof(ip_fields[3]));
                ciel_strlcpy(ip_fields[4], "149.112.112.112", sizeof(ip_fields[4]));
                set_status("Quad9 DNS selected — click Apply DNS Only");
                return true;
            }
            if (hit(e.x, e.y, 396, 52, 82, 26)) {
                start_async(ui, CIEL_IOCTL_NET_DHCP);
                return true;
            }
            for (int i = 0; i < 5; i++) {
                ciel_box_t b = ip_box(w, i);
                if (hit(e.x, e.y, b.x, b.y, b.width, b.height)) {
                    ip_focus = i;
                    ciel_input_event(&ip_edits[i], b, ip_fields[i], sizeof(ip_fields[i]), &e);
                    return true;
                }
            }
            if (hit(e.x, e.y, x, 286, 126, 28)) { apply_ip_and_dns(); return true; }
            if (hit(e.x, e.y, x + 134, 286, 124, 28)) { apply_dns_only(); return true; }
            if (hit(e.x, e.y, x + 266, 286, 98, 28)) { start_async(ui, CIEL_IOCTL_NET_DHCP); return true; }
            return false;
        }
        if (page == NET_TAB_CACHE) {
            lookup_focus = false;
            if (hit(e.x, e.y, x + cw - 168, 48, 76, 24)) {
                refresh_net();
                set_status("DNS cache refreshed");
                return true;
            }
            if (hit(e.x, e.y, x + cw - 86, 48, 86, 24)) {
                int cleared = ciel_ioctl(0, CIEL_IOCTL_NET_DNS_FLUSH, 0);
                refresh_net();
                char n[12], msg[64];
                ciel_u32(n, cleared > 0 ? (unsigned)cleared : 0);
                unsigned p = ciel_strlcpy(msg, "Flushed ", sizeof(msg));
                p += ciel_strlcpy(msg + p, n, sizeof(msg) - p);
                ciel_strlcpy(msg + p, " cached DNS entries", sizeof(msg) - p);
                set_status(msg);
                return true;
            }
            ciel_box_t lb = lookup_box(w);
            if (hit(e.x, e.y, lb.x, lb.y, lb.width, lb.height)) {
                lookup_focus = true;
                ciel_input_event(&lookup_edit, lb, lookup_host, sizeof(lookup_host), &e);
                return true;
            }
            if (hit(e.x, e.y, w - 104, 302, 82, 26)) {
                run_dns_lookup();
                return true;
            }
            return false;
        }
        if (page == NET_TAB_PROXY) {
            proxy_focus = -1;
            if (hit(e.x, e.y, x, 56, cw, 24)) {
                proxy_cfg.enabled = !proxy_cfg.enabled;
                return true;
            }
            char *vals[3] = {proxy_cfg.http_proxy, proxy_cfg.https_proxy, proxy_cfg.bypass};
            unsigned caps[3] = {sizeof(proxy_cfg.http_proxy), sizeof(proxy_cfg.https_proxy), sizeof(proxy_cfg.bypass)};
            for (int i = 0; i < 3; i++) {
                ciel_box_t b = proxy_box(w, i);
                if (hit(e.x, e.y, b.x, b.y, b.width, b.height)) {
                    proxy_focus = i;
                    ciel_input_event(&proxy_edits[i], b, vals[i], caps[i], &e);
                    return true;
                }
            }
            if (hit(e.x, e.y, x, 302, 112, 28)) {
                if (ciel_http_proxy_save(&proxy_cfg) == 0)
                    set_status("Proxy settings saved to ~/.config/network.conf");
                else
                    set_status("Could not save ~/.config/network.conf");
                return true;
            }
            if (hit(e.x, e.y, x + 120, 302, 86, 28)) {
                memset(&proxy_cfg, 0, sizeof(proxy_cfg));
                for (int i = 0; i < 3; i++)
                    proxy_edits[i] = (ciel_input_edit_t){0};
                ciel_http_proxy_save(&proxy_cfg);
                set_status("Proxy settings cleared");
                return true;
            }
            return false;
        }
        if (page == NET_TAB_CERTS) {
            for (int i = 0; i < 3; i++) {
                if (hit(e.x, e.y, x + i * 76, 48, 70, 24)) {
                    cert_filter = i;
                    cert_sel = 0;
                    cert_scroll = 0;
                    load_selected_cert_detail();
                    return true;
                }
            }
            /* List click */
            if (hit(e.x, e.y, x + 1, 80, cw - 14, 144)) {
                int row = (e.y - 80) / 20;
                int target = cert_scroll + row;
                if (target >= 0 && target < cert_visible_count()) {
                    cert_sel = target;
                    load_selected_cert_detail();
                    return true;
                }
            }
            /* Buttons */
            int by = 326;
            if (hit(e.x, e.y, x, by, 98, 26) || hit(e.x, e.y, x + 104, by, 108, 26)) {
                if (!cert_picker.pid) {
                    cert_install_system = hit(e.x, e.y, x + 104, by, 108, 26) ? 1 : 0;
                    if (ciel_portal_beside(&cert_picker, CIEL_FILE_OPEN, NULL, CIEL_PATH_HOME,
                                           "pem,crt") < 0)
                        set_status("Could not open file chooser");
                }
                return true;
            }
            if (hit(e.x, e.y, x + 218, by, 62, 26)) {
                show_cert_msgbox();
                return true;
            }
            if (hit(e.x, e.y, x + 286, by, 76, 26)) {
                int idx = cert_visible_at(cert_sel);
                if (idx >= 0) {
                    int want = certs[idx].disabled ? 0 : 1;
                    if (ciel_tls_cert_set_disabled(certs[idx].fp, want) == 0) {
                        certs[idx].disabled = (uint8_t)want;
                        load_selected_cert_detail();
                        set_status(want ? "Certificate disabled in trust store"
                                        : "Certificate re-enabled in trust store");
                    } else {
                        set_status("Could not update disabled.list");
                    }
                }
                return true;
            }
            if (hit(e.x, e.y, x + 368, by, 80, 26)) {
                int idx = cert_visible_at(cert_sel);
                if (idx >= 0 && certs[idx].source != CIEL_CERT_BUILTIN) {
                    if (ciel_msgbox("Remove Certificate",
                                    "Remove this installed CA certificate file from the trust store?",
                                    CIEL_MB_YES | CIEL_MB_NO, CIEL_MB_ICON_WARNING) == CIEL_MB_YES) {
                        if (ciel_tls_cert_remove(certs[idx].path) == 0) {
                            set_status("Certificate removed");
                            load_certs();
                        } else {
                            set_status("Could not remove certificate file");
                        }
                    }
                }
                return true;
            }
            return false;
        }
    }

    if (e.type == CIEL_GUI_KEY) {
        if (page == NET_TAB_IP_DNS && ip_focus >= 0) {
            if (e.code == CIEL_KEY_ESCAPE) { ip_focus = -1; return true; }
            if (e.code == CIEL_KEY_TAB) { ip_focus = (ip_focus + 1) % 5; return true; }
            if (e.code == CIEL_KEY_ENTER) {
                if (ip_focus >= 3) apply_dns_only();
                else apply_ip_and_dns();
                return true;
            }
            if (e.ch && !(e.mods & CIEL_MOD_CTRL) &&
                !((e.ch >= '0' && e.ch <= '9') || e.ch == '.'))
                return true;
            ciel_input_event(&ip_edits[ip_focus], ip_box(w, ip_focus),
                             ip_fields[ip_focus], sizeof(ip_fields[ip_focus]), &e);
            return true;
        }
        if (page == NET_TAB_CACHE && lookup_focus) {
            if (e.code == CIEL_KEY_ESCAPE) { lookup_focus = false; return true; }
            if (e.code == CIEL_KEY_ENTER) { run_dns_lookup(); return true; }
            ciel_input_event(&lookup_edit, lookup_box(w), lookup_host, sizeof(lookup_host), &e);
            return true;
        }
        if (page == NET_TAB_PROXY && proxy_focus >= 0) {
            if (e.code == CIEL_KEY_ESCAPE) { proxy_focus = -1; return true; }
            if (e.code == CIEL_KEY_TAB) { proxy_focus = (proxy_focus + 1) % 3; return true; }
            if (e.code == CIEL_KEY_ENTER) {
                if (ciel_http_proxy_save(&proxy_cfg) == 0)
                    set_status("Proxy settings saved to ~/.config/network.conf");
                return true;
            }
            char *vals[3] = {proxy_cfg.http_proxy, proxy_cfg.https_proxy, proxy_cfg.bypass};
            unsigned caps[3] = {sizeof(proxy_cfg.http_proxy), sizeof(proxy_cfg.https_proxy), sizeof(proxy_cfg.bypass)};
            ciel_input_event(&proxy_edits[proxy_focus], proxy_box(w, proxy_focus),
                             vals[proxy_focus], caps[proxy_focus], &e);
            return true;
        }
        if (page == NET_TAB_CERTS) {
            int vis = cert_visible_count();
            if (vis > 0) {
                int old = cert_sel;
                if (e.code == CIEL_KEY_UP && cert_sel > 0) cert_sel--;
                else if (e.code == CIEL_KEY_DOWN && cert_sel + 1 < vis) cert_sel++;
                else if (e.code == CIEL_KEY_PAGEUP) cert_sel = cert_sel > 7 ? cert_sel - 7 : 0;
                else if (e.code == CIEL_KEY_PAGEDOWN) cert_sel = cert_sel + 7 < vis ? cert_sel + 7 : vis - 1;
                else if (e.code == CIEL_KEY_ENTER) { show_cert_msgbox(); return true; }
                if (cert_sel != old) {
                    if (cert_sel < cert_scroll) cert_scroll = cert_sel;
                    if (cert_sel >= cert_scroll + 7) cert_scroll = cert_sel - 6;
                    load_selected_cert_detail();
                    return true;
                }
            }
        }
    }
    return false;
}
