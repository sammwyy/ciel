#include "browser.h"
#include <ciel/media.h>
#include <ciel/string.h>
#include <stdlib.h>

enum { VIDEO_W = 320, VIDEO_H = 192, MAX_FRAMES = 8192 };
typedef struct { unsigned offset, size; } frame_t;

/* One decoder per window. A paused tab can keep its place, but starting
 * another player always releases the old PCM queue and frame storage. */
static struct {
    media_t *owner;
    transfer_t transfer;
    int fd, audio;
    const char *error;
    ciel_sound_t sound;
    int16_t samples[512];
    unsigned pending, at, submitted, position, total;
    bool paused, draining;
    frame_t *frames;
    uint32_t *pixels;
    unsigned width, height, period, deadline, left;
} player = {.fd = -1, .audio = -1};

bool player_active(void)
{
    return player.fd >= 0 && !player.paused;
}

bool player_loading(const media_t *media)
{
    return player.owner == media && player.transfer.pid > 0;
}

void player_close(media_t *media)
{
    if (!media || media != player.owner)
        return;
    load_cancel(&player.transfer);
    if (player.audio >= 0)
        ciel_audio_control(player.audio, CIEL_AUDIO_CLOSE);
    ciel_sound_close(&player.sound);
    if (player.fd >= 0)
        ciel_close(player.fd);
    free(player.frames);
    free(player.pixels);
    memset(&player, 0, sizeof(player));
    player.fd = player.audio = -1;
}

static void failed(const char *reason)
{
    media_t *m = player.owner;
    player_close(m);
    player.owner = m;
    player.error = reason;
}

static unsigned little(const unsigned char *s)
{
    return s[0] | s[1] << 8 | s[2] << 16 | (unsigned)s[3] << 24;
}

static bool read_at(unsigned offset, void *data, unsigned n)
{
    return ciel_seek(player.fd, offset) == offset && ciel_read(player.fd, data, n) == (int)n;
}

/* Index only the first video stream of a conventional AVI. Do not trust
 * idx1 offsets or use the file's frame count to size the allocation. */
static bool avi(unsigned bytes)
{
    unsigned char h[12];
    if (bytes < 12 || !read_at(0, h, 12) || memcmp(h, "RIFF", 4) || memcmp(h + 8, "AVI ", 4) ||
        little(h + 4) < 4 || little(h + 4) > bytes - 8)
        return false;
    unsigned end = little(h + 4) + 8, capacity = 0, chunks = 0;
    for (unsigned pos = 12; end - pos >= 12;) {
        if (++chunks > 32768 || !read_at(pos, h, 12))
            return false;
        unsigned size = little(h + 4);
        pos += 8;
        if (size + (uint64_t)(size & 1) > end - pos)
            return false;
        if (!memcmp(h, "LIST", 4) && size >= 4) {
            bool movie = !memcmp(h + 8, "movi", 4);
            if (movie || !memcmp(h + 8, "hdrl", 4)) {
                unsigned stop = pos + size;
                for (unsigned at = pos + 4; stop - at >= 8;) {
                    if (++chunks > 32768 || !read_at(at, h, 8))
                        return false;
                    unsigned n = little(h + 4);
                    at += 8;
                    if (n + (uint64_t)(n & 1) > stop - at)
                        return false;
                    if (!movie && !memcmp(h, "avih", 4) && n >= 4 && read_at(at, h, 4)) {
                        unsigned ms = little(h) / 1000;
                        player.period = ms < 40 ? 40 : ms > 10000 ? 10000 : ms;
                    }
                    if (movie && (!memcmp(h, "00dc", 4) || !memcmp(h, "00db", 4)) && n) {
                        if (player.total == MAX_FRAMES || n < 3)
                            return false;
                        if (player.total == capacity) {
                            capacity = capacity ? capacity * 2 : 64;
                            frame_t *frames = realloc(player.frames, capacity * sizeof(*frames));
                            if (!frames) return false;
                            player.frames = frames;
                        }
                        player.frames[player.total++] = (frame_t){at, n};
                    }
                    at += n + (n & 1);
                }
            }
        }
        pos += size + (size & 1);
    }
    if (!player.period || !player.total)
        return false;
    player.pixels = malloc(VIDEO_W * VIDEO_H * sizeof(uint32_t));
    return player.pixels != NULL;
}

static int frame_read(void *ctx, void *data, unsigned n)
{
    (void)ctx;
    if (n > player.left) n = player.left;
    if (!n) return 0;
    int got = ciel_read(player.fd, data, n);
    if (got > 0) player.left -= got;
    return got;
}

static bool show_frame(unsigned index)
{
    frame_t frame = player.frames[index];
    unsigned char magic[2];
    player.left = frame.size;
    if (!read_at(frame.offset, magic, 2) || magic[0] != 255 || magic[1] != 216 ||
        ciel_seek(player.fd, frame.offset) < 0 ||
        ciel_image_fit_stream(frame_read, NULL, player.pixels, VIDEO_W, VIDEO_H,
                              &player.width, &player.height))
        return false;
    player.position = index + 1;
    ciel_load_info_t info = {0};
    ciel_loadinfo(&info);
    player.deadline = info.uptime_ms + player.period;
    return true;
}

static void pcm(unsigned pos)
{
    if (player.audio >= 0)
        ciel_audio_control(player.audio, CIEL_AUDIO_CLOSE);
    player.audio = ciel_audio_open(player.sound.sample_rate);
    player.position = player.submitted = pos;
    player.pending = player.at = 0;
    player.draining = false;
    if (player.audio < 0)
        failed("Audio unavailable");
    else if (player.paused)
        ciel_audio_control(player.audio, CIEL_AUDIO_PAUSE);
}

bool player_complete(int pid)
{
    if (pid <= 0 || player.transfer.pid != pid)
        return false;
    resource_t r;
    int state = load_poll(&player.transfer, &r);
    if (state < 0)
        failed("Load failed");
    if (state <= 0)
        return true;
    player.fd = r.fd;
    if (player.owner->video) {
        if (!avi(r.size) || !show_frame(0))
            failed("Need MJPEG AVI");
    } else if (ciel_seek(r.fd, 0) || ciel_sound_open_file(r.fd, &player.sound) < 0)
        failed("Unsupported audio");
    else {
        player.total = player.sound.frames_remaining == UINT32_MAX ? 0 : player.sound.frames_remaining;
        pcm(0);
    }
    return true;
}

static void pump_audio(void)
{
    int queued = ciel_audio_control(player.audio, CIEL_AUDIO_QUEUED);
    if (queued < 0) {
        failed("Audio error");
        return;
    }
    if ((unsigned)queued <= player.submitted)
        player.position = player.submitted - queued;
    if (player.draining) {
        if (!queued) player_close(player.owner);
        return;
    }
    while ((unsigned)queued < player.sound.sample_rate / 3) {
        if (!player.pending) {
            int frames = player.sound.frames_remaining ?
                ciel_sound_read(&player.sound, player.samples, 256) : 0;
            if (frames <= 0) {
                if (frames < 0 || player.sound.frames_remaining)
                    failed("Audio error");
                else {
                    ciel_audio_control(player.audio, CIEL_AUDIO_DRAIN);
                    player.draining = true;
                }
                return;
            }
            player.pending = frames;
            player.at = 0;
        }
        int n = ciel_pcm_write(player.audio, player.samples + player.at * 2, player.pending);
        if (n <= 0) return;
        player.at += n;
        player.pending -= n;
        player.submitted += n;
        queued += n;
    }
}

media_t *player_tick(void)
{
    if (!player_active()) return NULL;
    media_t *m = player.owner;
    if (m->video) {
        ciel_load_info_t info;
        if (ciel_loadinfo(&info) || (int32_t)(info.uptime_ms - player.deadline) < 0)
            return NULL;
        if (player.position == player.total)
            player_close(m);
        else if (!show_frame(player.position))
            failed("Video error");
    } else
        pump_audio();
    return m;
}

void player_event(media_t *media, int x, int width)
{
    if (x >= 64 && x < 112) {
        player_close(media);
        return;
    }
    if (media != player.owner || player.error) {
        player_close(player.owner);
        player.owner = media;
        if (!load_start(&player.transfer, media->url, NULL, UINT32_MAX - 1, LOAD_MEDIA))
            failed("Load failed");
    } else if (player_loading(media))
        player_close(media);
    else if (x >= 118 && x < width - 8 && player.total) {
        unsigned pos = (uint64_t)(x - 118) * player.total / (width - 126);
        if (media->video) {
            if (!show_frame(pos)) failed("Video error");
        } else if (!ciel_sound_seek(&player.sound, player.fd, pos))
            pcm(pos);
    } else if (media->video || !ciel_audio_control(player.audio,
               player.paused ? CIEL_AUDIO_RESUME : CIEL_AUDIO_PAUSE))
        player.paused = !player.paused;
}

void player_draw(ciel_canvas_t *c, const box_t *b, int y, bool focused)
{
    bool current = player.owner == b->media;
    int x = b->x, w = b->w, h = b->h - 32;
    const ciel_gui_theme_t *t = c->theme;
    if (h > 0) {
        if ((current && player.pixels) || !b->image || !b->image->pixels)
            ciel_canvas_fill(c, x, y, w, h, 0x10161e);
        if (current && player.pixels) {
            int dw = w, dh = w * player.height / player.width;
            if (dh > h) {
                dh = h;
                dw = h * player.width / player.height;
            }
            ciel_canvas_image(c, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh,
                              player.pixels, player.width, player.height);
        }
        y += h;
    }
    ciel_canvas_fill(c, x, y, w, 32, t->panel);
    ciel_canvas_frame(c, x, y, w, 32, focused ? t->accent : t->border);
    const char *label = player_loading(b->media) ? "Wait" :
        current && player_active() ? "Pause" : "Play";
    if (w >= 64) ciel_canvas_button(c, x + 4, y + 4, 56, 24, label, false);
    if (w >= 114) ciel_canvas_button(c, x + 64, y + 4, 46, 24, "Stop", false);
    if (w < 130) return;
    if (current && player.error)
        ciel_canvas_text(c, x + 118, y + 8, w - 126, player.error, t->danger);
    else {
        ciel_canvas_fill(c, x + 118, y + 13, w - 126, 6, t->border);
        if (current && player.total) {
            unsigned done = (uint64_t)player.position * (w - 126) / player.total;
            ciel_canvas_fill(c, x + 118, y + 13, done, 6, t->accent);
        }
    }
}
