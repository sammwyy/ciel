#include "player.h"
#include <ciel/media.h>
#include <ciel/string.h>

static int audio = -1;
static int fd = -1;
static uint32_t submitted;
static ciel_sound_t wav;
static int16_t samples[256 * 2];
static unsigned pending, pending_at;
static int draining;
static int low[2];

void close_track(void)
{
    ciel_sound_close(&wav);
    if (audio >= 0)
        ciel_audio_control(audio, CIEL_AUDIO_CLOSE);
    if (fd >= 0)
        ciel_close(fd);
    fd = audio = -1;
}

void start_track(int index)
{
    if (index < 0 || index >= player.count)
        return;
    track_t *t = &player.tracks[index];
    char track[CIEL_PATH_MAX];
    if (ciel_path_join(player.folders[t->folder], t->name, track, sizeof(track)))
        return;
    close_track();
    player.current = player.selected = index;
    player.error = player.notice = NULL;
    pending = pending_at = submitted = player.played_frames = 0;
    player.total_frames = player.rate = 0;
    low[0] = low[1] = 0;
    player.paused = player.finished = false;
    draining = 0;
    fd = ciel_open(track);
    load_cover(t->folder, fd);
    if (fd < 0) {
        player.error = "Cannot open audio file";
        return;
    }
    if (ciel_sound_open_file(fd, &wav) < 0) {
        player.error = "Unsupported or damaged audio";
        close_track();
        return;
    }
    player.total_frames = wav.frames_remaining == UINT32_MAX ? 0 : wav.frames_remaining;
    player.rate = wav.sample_rate;
    if (player.total_frames)
        t->tags.seconds = player.total_frames / player.rate +
                     (player.total_frames % player.rate >= player.rate / 2);
    ciel_pcm_format_t format = { wav.sample_rate, 2, 16 };
    audio = ciel_pcm_open(&format);
    if (audio < 0) {
        player.error = "PCM audio unavailable or busy";
        close_track();
    }
}

void toggle_pause(void)
{
    if (audio < 0)
        start_track(player.selected);
    else if (!ciel_audio_control(audio, player.paused ? CIEL_AUDIO_RESUME : CIEL_AUDIO_PAUSE))
        player.paused = !player.paused;
}

void skip_track(int direction, bool automatic)
{
    if (!player.count)
        return;
    int next = -1;
    if (automatic && player.repeat)
        next = player.current;
    if (next < 0 && direction > 0) {
        for (int i = 0; i < player.count; i++)
            if (player.tracks[i].queued &&
                (next < 0 || player.tracks[i].queued < player.tracks[next].queued))
                next = i;
        if (next >= 0) {
            player.tracks[next].queued = 0;
            rebuild();
        }
    }
    if (next < 0 && player.shown) {
        int pos = 0;
        while (pos < player.shown && player.rows[pos] != player.current)
            pos++;
        if (player.shuffle && player.shown > 1) {
            ciel_load_info_t clock = {0};
            ciel_loadinfo(&clock);
            direction = 1 + clock.uptime_ms % (player.shown - 1);
        }
        if (automatic && !player.shuffle && pos + direction >= player.shown)
            return;
        if (pos == player.shown)
            next = player.rows[direction < 0 ? player.shown - 1 : 0];
        else
            next = player.rows[(pos + direction + player.shown) % player.shown];
    }
    start_track(next);
}

/* A one-pole low shelf; leave the flat path bit-exact. */
static void equalize(unsigned frames)
{
    if (!player.bass)
        return;
    int coefficient = 1024 * 900 / (int)player.rate;
    for (unsigned i = 0; i < frames * 2; i++) {
        int *state = &low[i % 2];
        *state += (samples[i] - *state) * coefficient / 1024;
        int v = samples[i] + *state / 2;
        samples[i] = v < -32768 ? -32768 : v > 32767 ? 32767 : v;
    }
}

void seek_to(unsigned frame)
{
    if (fd < 0 || !wav.channels || frame > player.total_frames || !player.total_frames)
        return;
    unsigned was_paused = player.paused;
    if (ciel_sound_seek(&wav, fd, frame) < 0) {
        player.error = "Cannot seek in this track";
        close_track();
        return;
    }
    if (audio >= 0)
        ciel_audio_control(audio, CIEL_AUDIO_CLOSE);
    audio = -1;
    ciel_pcm_format_t format = { wav.sample_rate, 2, 16 };
    audio = ciel_pcm_open(&format);
    if (audio < 0) {
        player.error = "Audio unavailable after seek";
        close_track();
        return;
    }
    wav.frames_remaining = player.total_frames - frame;
    submitted = frame;
    player.played_frames = frame;
    pending = pending_at = draining = 0;
    low[0] = low[1] = 0;
    player.finished = false;
    player.paused = was_paused;
    if (player.paused)
        ciel_audio_control(audio, CIEL_AUDIO_PAUSE);
}

void send_samples(void)
{
    if (audio < 0 || player.paused || player.error || player.finished)
        return;
    /* Maintain half a second of headroom across a full library repaint.
     * A fixed five blocks per 40 ms tick starves 44.1/48 kHz streams. */
    int queued = ciel_audio_control(audio, CIEL_AUDIO_QUEUED);
    if (queued < 0)
        return;
    while ((unsigned)queued < player.rate / 2) {
        if (!pending && wav.frames_remaining) {
            int frames = ciel_sound_read(&wav, samples, 256);
            if (!frames && !wav.frames_remaining) {
                player.total_frames = submitted;
                break;
            }
            if (frames <= 0) {
                player.error = "Unexpected end of audio data";
                close_track();
                return;
            }
            pending = (unsigned)frames;
            pending_at = 0;
            equalize(pending);
        }
        if (!pending)
            break;
        int sent = ciel_pcm_write(audio, samples + pending_at * 2, pending);
        if (sent <= 0)
            break;
        pending -= (unsigned)sent;
        pending_at += (unsigned)sent;
        submitted += (unsigned)sent;
        queued += sent;
    }
    if (!wav.frames_remaining && !pending && !draining) {
        ciel_audio_control(audio, CIEL_AUDIO_DRAIN);
        draining = 1;
    }
    queued = ciel_audio_control(audio, CIEL_AUDIO_QUEUED);
    if (queued >= 0 && (unsigned)queued <= submitted)
        player.played_frames = submitted - (unsigned)queued;
    if (draining && queued == 0) {
        player.finished = 1;
        player.played_frames = player.total_frames;
        close_track();
        skip_track(1, true);
    }
}
