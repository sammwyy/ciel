#include "internal.h"
#include <ciel/compositor.h>
#include <ciel/fs/vfs.h>
#include <ciel/lib/printf.h>
#include <ciel/mm/heap.h>

static unsigned shot_seq;

static void put_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)(v >> 8);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xff);
    p[1] = (uint8_t)((v >> 8) & 0xff);
    p[2] = (uint8_t)((v >> 16) & 0xff);
    p[3] = (uint8_t)(v >> 24);
}

void shell_screenshot(bool active_window)
{
    const fb_info_t *fb = gfx_info();
    if (!fb || !fb->back || !fb->width || !fb->height) {
        desktop_notify("Screenshot unavailable");
        return;
    }

    rect_t area = rect_make(0, 0, fb->width, fb->height);
    if (active_window) {
        window_t *w = wm_focused();
        if (w && !w->minimized)
            area = rect_intersect(w->frame, area);
    }
    if (rect_empty(area)) {
        desktop_notify("Nothing to capture");
        return;
    }

    const char *dir_path = known_path(CIEL_PATH_PICTURES);
    fs_node_t *dir = NULL;
    if (fs_mkdir_p(fs_root(), dir_path, &dir) != FS_OK || !dir) {
        dir_path = known_path(CIEL_PATH_HOME);
        if (fs_lookup(fs_root(), dir_path, &dir) != FS_OK || !dir) {
            desktop_notify("Could not access Pictures folder");
            return;
        }
    }

    rtc_time_t now;
    rtc_read(&now);
    char name[48];
    shot_seq++;
    if (now.valid) {
        ksnprintf(name, sizeof(name), "shot-%04u%02u%02u-%02u%02u%02u-%u.bmp",
                  now.year, now.month, now.day, now.hour, now.minute, now.second, shot_seq);
    } else {
        ksnprintf(name, sizeof(name), "shot-%u.bmp", shot_seq);
    }

    fs_node_t *file = NULL;
    if (fs_create(dir, name, &file) != FS_OK || !file) {
        desktop_notify("Could not save screenshot");
        return;
    }

    uint32_t stride = ((uint32_t)area.w * 3u + 3u) & ~3u;
    uint32_t img_bytes = stride * (uint32_t)area.h;
    uint8_t *row = kmalloc(stride);
    if (!row) {
        desktop_notify("Out of memory saving screenshot");
        return;
    }

    uint8_t hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B';
    hdr[1] = 'M';
    put_le32(hdr + 2, 54u + img_bytes);
    put_le32(hdr + 10, 54u);
    put_le32(hdr + 14, 40u);
    put_le32(hdr + 18, (uint32_t)area.w);
    put_le32(hdr + 22, (uint32_t)area.h);
    put_le16(hdr + 26, 1u);
    put_le16(hdr + 28, 24u);
    put_le32(hdr + 34, img_bytes);

    fs_result_t r = fs_write_at(file, 0, hdr, sizeof(hdr));
    uint64_t off = sizeof(hdr);
    if (fb->band_h > 0) {
        int end_y = area.y + area.h;
        for (int by_end = end_y; r == FS_OK && by_end > area.y; ) {
            int by = MAX(area.y, by_end - fb->band_h);
            rect_t band = rect_make(area.x, by, area.w, by_end - by);
            compositor_render_band(band);
            for (int sy = by_end - 1; r == FS_OK && sy >= by; sy--) {
                memset(row, 0, stride);
                for (int x = 0; x < area.w; x++) {
                    uint32_t px = fb_read_px(fb, area.x + x, sy);
                    row[x * 3 + 0] = (uint8_t)(px & 0xff);
                    row[x * 3 + 1] = (uint8_t)((px >> 8) & 0xff);
                    row[x * 3 + 2] = (uint8_t)((px >> 16) & 0xff);
                }
                r = fs_write_at(file, off, row, stride);
                off += stride;
            }
            by_end = by;
        }
        gfx_band_end();
    } else {
        for (int y = area.h - 1; r == FS_OK && y >= 0; y--) {
            memset(row, 0, stride);
            for (int x = 0; x < area.w; x++) {
                uint32_t px = fb_read_px(fb, area.x + x, area.y + y);
                row[x * 3 + 0] = (uint8_t)(px & 0xff);
                row[x * 3 + 1] = (uint8_t)((px >> 8) & 0xff);
                row[x * 3 + 2] = (uint8_t)((px >> 16) & 0xff);
            }
            r = fs_write_at(file, off, row, stride);
            off += stride;
        }
    }
    kfree(row);

    if (r == FS_OK) {
        desktop_notify("Saved %s", name);
        klog("[shot] saved %s/%s (%dx%d)\n", dir_path, name, area.w, area.h);
    } else {
        desktop_notify("Failed to write screenshot");
    }
}
