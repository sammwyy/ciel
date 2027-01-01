#include "view.h"

enum { HEADER = CIEL_MENU_HEIGHT + 5, LIST = HEADER + 25, LINE = 22, SIDE = 129, TRACK = 76, FOOT = 54 };
enum { RO, RW, OFFLINE, FREE, SYSTEM, REPAIR };

/* Media roles stay recognizable across desktop themes. */
static const struct { const char *label; unsigned color; } kinds[] = {
    {"Read-only", 0x3267c3}, {"Writable", 0x16835f}, {"Offline", 0xbe731b},
    {"Unallocated", 0x303642}, {"Reserved", 0x796397}, {"Repair", 0xc2363c}
};

static int role(const disk_t *disk)
{
    unsigned f = disk->info.flags;
    if (f & CIEL_DISK_INSTALLED) return OFFLINE;
    if (f & CIEL_DISK_PROTECTED) return SYSTEM;
    if (f & CIEL_DISK_RECOVERY) return REPAIR;
    if (f & CIEL_DISK_WRITABLE) return RW;
    if (disk->blank) return FREE;
    return *disk->info.mount ? RO : OFFLINE;
}

static const char *title(const disk_t *disk)
{
    const ciel_disk_info_t *d = &disk->info;
    if (*d->mount) return d->mount;
    if (d->flags & CIEL_DISK_INSTALLED) return "Installed Ciel";
    if (d->flags & CIEL_DISK_PROTECTED) return "System disk";
    if (disk->blank) return "Uninitialized";
    if (d->start) return d->name;
    return disk->managed ? (disk->gpt ? "Basic (GPT)" : "Basic (MBR)") : (d->flags & CIEL_DISK_PARTITIONED) ?
           "Partitioned" : "Whole disk";
}

static void capacity(char text[20], uint64_t mib)
{
    unsigned unit = 0;
    while (mib > 9999 && unit < 3) {
        mib >>= 10;
        unit++;
    }
    ciel_u32(text, mib);
    ciel_strlcpy(text + strlen(text), (const char *[]){" MiB", " GiB", " TiB", " PiB"}[unit], 6);
}

static uint64_t size_mib(const ciel_disk_info_t *d)
{
    return (d->sectors * d->sector_size) >> 20;
}

static void segment(disk_view_t *v, int x, int y, int width, int row, unsigned gap, unsigned start)
{
    if (width >= 2 && v->segments < DISK_PAGE * 3)
        v->map[v->segments++] = (segment_t){{x, y, width, TRACK - 4}, row, gap, start};
}

/* Shift both operands together so even large GPT disks need only 32-bit
 * division. Geometry is computed once, not per tile, and shared with input. */
static int offset(uint64_t sector, uint64_t total, int width)
{
    while (total > UINT32_MAX / (unsigned)width) {
        total >>= 1;
        sector >>= 1;
    }
    return (unsigned)sector * width / (unsigned)total;
}

static void track(disk_view_t *v, int y, const disk_t *rows, int base, int end, bool partial)
{
    const ciel_disk_info_t *d = &rows[base].info;
    int span = v->width - SIDE - 9;
    segment(v, 7, y, SIDE - 10, base, 0, 0);
    if (end == base + 1 && !rows[base].managed) {
        segment(v, SIDE, y, span, base, 0, 0);
        return;
    }
    int order[DISK_PAGE], n = 0;
    for (int i = base; i < end; i++) {
        if (!rows[i].info.start)
            continue;
        int j = n++;
        while (j && rows[order[j - 1]].info.start > rows[i].info.start) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = i;
    }
    uint64_t start = rows[base].managed ? 2048 : 0;
    uint64_t limit = d->disk_sectors - (rows[base].gpt ? 33 : 0);
    uint64_t total = limit - start, cursor = start;
    bool gaps = rows[base].managed && !partial && !d->start;
    for (int i = 0; i <= n; i++) {
        uint64_t next = i == n ? limit : rows[order[i]].info.start;
        int x = offset(next - start, total, span);
        if (gaps && next - cursor >= 2048) {
            int left = offset(cursor - start, total, span);
            segment(v, SIDE + left, y, x - left, base, (next - cursor) >> 11, cursor >> 11);
        }
        if (i == n)
            break;
        cursor = next + rows[order[i]].info.sectors;
        segment(v, SIDE + x, y, offset(cursor - start, total, span) - x, order[i], 0, 0);
    }
}

void disk_layout(disk_view_t *v, int w, int h, const disk_t *rows, int n, int selected, bool more)
{
    int devices[DISK_PAGE + 1], disks = 0, current = 0;
    for (int i = 0; i < n; i++) {
        if (!i || !rows[i].info.start)
            devices[disks++] = i;
        if (i == selected)
            current = disks - 1;
    }
    devices[disks] = n;
    int tracks = (h - FOOT - LIST - 3 * LINE - 12) / TRACK;
    if (tracks > disks) tracks = disks;
    if (!v->show_map)
        tracks = 0;
    int top = v->show_map ? h - FOOT - tracks * TRACK : h - 25;
    int lines = (top - LIST - 10) / LINE;
    int first = selected < lines ? 0 : selected - lines + 1;
    *v = (disk_view_t){.width = w, .height = h, .top = top, .first = first, .show_map = v->show_map,
                        .visible = n - first < lines ? n - first : lines};
    int begin = current < tracks ? 0 : current - tracks + 1;
    for (int i = 0; i < tracks; i++) {
        int at = begin + i;
        track(v, top + i * TRACK, rows, devices[at], devices[at + 1], more && at == disks - 1);
    }
}

int disk_hit(const disk_view_t *v, int x, int y, unsigned *gap, unsigned *length)
{
    if (y >= LIST && y < LIST + v->visible * LINE)
        return v->first + (y - LIST) / LINE;
    for (int i = 0; i < v->segments; i++) {
        ciel_box_t b = v->map[i].box;
        if (x >= b.x && x < b.x + b.width && y >= b.y && y < b.y + b.height) {
            *gap = v->map[i].gap_start;
            *length = v->map[i].gap_mib;
            return v->map[i].row;
        }
    }
    return -1;
}

static void paint_track(ciel_canvas_t *c, const segment_t *s, const disk_t *row, bool selected)
{
    const ciel_gui_theme_t *t = c->theme;
    const ciel_disk_info_t *d = &row->info;
    int x = s->box.x, y = s->box.y, w = s->box.width - 1, h = s->box.height;
    if (c->ty >= y + h || c->ty + c->height <= y || c->tx >= x + w || c->tx + c->width <= x)
        return;
    char text[20];
    if (x < SIDE) {
        ciel_canvas_gradient(c, x, y, w, h, t->panel_light, t->panel);
        ciel_canvas_frame(c, x, y, w, h, selected ? t->accent : t->border);
        ciel_canvas_icon(c, "drive", x + 7, y + 8, 16);
        ciel_canvas_text(c, x + 29, y + 8, w - 33, d->name, t->foreground);
        capacity(text, (d->disk_sectors * d->sector_size) >> 20);
        ciel_canvas_text(c, x + 9, y + 28, w - 14, text, t->foreground);
        ciel_canvas_text(c, x + 9, y + 47, w - 14, d->flags & CIEL_DISK_INSTALLED ? "Offline" :
                         d->flags & CIEL_DISK_PROTECTED ?
                         "Protected" : row->gpt ? "Basic GPT" : row->managed ? "Basic MBR" : "Online", t->muted);
        return;
    }
    unsigned color = kinds[s->gap_mib ? FREE : role(row)].color;
    ciel_canvas_fill(c, x, y, w, h, selected ? t->background : t->surface);
    ciel_canvas_fill(c, x, y, w, 11, color);
    ciel_canvas_frame(c, x, y, w, h, selected ? t->foreground : t->border);
    if (selected && w > 4)
        ciel_canvas_frame(c, x + 1, y + 1, w - 2, h - 2, t->foreground);
    if (w < 32)
        return;
    capacity(text, s->gap_mib ? s->gap_mib : size_mib(d));
    ciel_canvas_text(c, x + 8, y + 15, w - 12, s->gap_mib ? "Unallocated" : title(row), t->foreground);
    ciel_canvas_text(c, x + 8, y + 32, w - 12, text, t->foreground);
    int pos = 18 + (int)font_measure(c->font, text, sizeof(text));
    if (w > pos + 40)
        ciel_canvas_text(c, x + pos, y + 32, w - pos - 6, d->filesystem, t->muted);
    ciel_canvas_text(c, x + 8, y + 49, w - 12, s->gap_mib ?
                     (s->gap_mib >= 4 ? "Free space" : "Too small") : disk_state(row), t->muted);
}

void disk_paint(const disk_view_t *v, ciel_canvas_t *c, const disk_t *rows, int n, int selected,
                bool admin, const char *message)
{
    const ciel_gui_theme_t *t = c->theme;
    int w = v->width, h = v->height;
    ciel_canvas_fill(c, 6, HEADER, w - 12, v->top - HEADER - 8, t->surface);
    ciel_canvas_gradient(c, 7, HEADER + 1, w - 14, 24, t->panel_light, t->panel);
    ciel_canvas_frame(c, 6, HEADER, w - 12, v->top - HEADER - 8, t->border);
    int col[] = {13, w - 438, w - 344, w - 267, w - 175, w - 65, w - 6};
    const char *headers[] = {"Volume", "Device", "Format", "Capacity", "Status", "Saved"};
    for (int i = 0; i < 6; i++) {
        if (i)
            ciel_canvas_fill(c, col[i] - 7, HEADER + 3, 1, 19, t->border);
        ciel_canvas_text(c, col[i], HEADER + 5, col[i + 1] - col[i] - 7, headers[i], t->foreground);
    }
    for (int i = 0; i < v->visible; i++) {
        int y = LIST + i * LINE;
        if (c->ty >= y + LINE || c->ty + c->height <= y)
            continue;
        int index = i + v->first;
        const disk_t *row = rows + index;
        const ciel_disk_info_t *d = &row->info;
        if (index == selected)
            ciel_canvas_selection(c, (ciel_box_t){7, y, w - 14, LINE});
        char text[20];
        capacity(text, size_mib(d));
        const char *cells[] = {title(row), d->name, *d->filesystem ? d->filesystem : "-", text,
            d->flags & CIEL_DISK_LOCKED ? "In use" : d->flags & CIEL_DISK_INSTALLED ? "Offline" :
            d->flags & CIEL_DISK_PROTECTED ? "Reserved" : disk_state(row),
            d->flags & CIEL_DISK_SAVED ? "Yes" : "-"};
        int indent = d->start ? 16 : 0;
        ciel_canvas_icon(c, (d->flags & CIEL_DISK_PROTECTED) && !(d->flags & CIEL_DISK_INSTALLED) ?
                         "lock" : "drive", col[0] + indent, y + 3, 16);
        for (int j = 0; j < 6; j++) {
            int x = col[j] + (!j ? indent + 22 : 0);
            ciel_canvas_text(c, x, y + 3, col[j + 1] - x - 7, cells[j],
                             index == selected ? t->accent_text : t->foreground);
        }
    }
    for (int i = 0; i < v->segments; i++) {
        const segment_t *s = &v->map[i];
        paint_track(c, s, rows + s->row, s->row == selected && s->gap_start == rows[selected].gap_start);
    }
    if (v->show_map)
        ciel_canvas_fill(c, 0, h - FOOT, w, FOOT, t->surface);
    int x = 10;
    for (int i = 0; v->show_map && i < 6; i++) {
        ciel_canvas_fill(c, x, h - 45, 12, 12, kinds[i].color);
        ciel_canvas_text(c, x + 17, h - 47, 96, kinds[i].label, t->foreground);
        x += 31 + (int)font_measure(c->font, kinds[i].label, 32);
    }
    ciel_canvas_gradient(c, 0, h - 25, w, 25, t->panel, t->background);
    ciel_canvas_text(c, 10, h - 20, w - 135, message ? message : n && *rows[selected].info.identity ?
                     rows[selected].info.identity : "Right-click a volume for actions", t->foreground);
    ciel_canvas_text(c, w - 115, h - 20, 110, admin ? "Disk admin" : "View only", t->muted);
}

ciel_dialog_t properties_dialog(int w, int h)
{
    return (ciel_dialog_t){{(w - 472) / 2, (h - 258) / 2, 472, 258}, "Properties", NULL, "Close"};
}

void disk_properties(ciel_canvas_t *c, const disk_t *row, unsigned gap_length)
{
    const ciel_gui_theme_t *t = c->theme;
    const ciel_disk_info_t *d = &row->info;
    ciel_dialog_t dialog = properties_dialog(c->surface_width, c->surface_height);
    int x = dialog.box.x, y = dialog.box.y;
    ciel_canvas_dialog(c, dialog);
    ciel_canvas_icon(c, "drive", x + 14, y + 33, 32);
    ciel_canvas_text(c, x + 56, y + 40, 400, gap_length ? "Unallocated space" : title(row), t->foreground);
    char size[20], start[20], sector[11], path[80] = "/volumes/";
    capacity(size, gap_length ? gap_length : size_mib(d));
    capacity(start, row->gap_start);
    ciel_u32(sector, d->sector_size);
    ciel_strlcpy(path + 9, d->mount, sizeof(path) - 9);
    const char *keys[] = {"Device", "Capacity", "Bytes/sector", gap_length ? "Offset" : "Access",
                          "Mount path", "Identity"};
    const char *values[] = {d->name, size, sector, gap_length ? start : disk_state(row), *d->mount ? path : "-",
                            *d->identity ? d->identity : "-"};
    for (int i = 0; i < 6; i++) {
        int top = y + 74 + 22 * i;
        ciel_canvas_text(c, x + 17, top, 114, keys[i], t->muted);
        ciel_canvas_text(c, x + 138, top, 320, values[i], t->foreground);
    }
}
