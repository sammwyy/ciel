#define ARCADE_IMPL 1
#include "arcade.h"
#include <midi.h>
#include <stdlib.h>

#define music (arcade_state()->music)
#define effects (arcade_state()->effects)
#define muted (arcade_state()->muted)

static midi_bank_t bank;
static uint8_t *bank_data;
static midi_player_t player;
static uint8_t song[4096];
static int song_size, audio = -1, pending, tail;
static int16_t pcm[1024];

static int load(const char *path, void *data, unsigned cap)
{
    int fd = ciel_open(path);
    if (fd < 0)
        return 0;
    unsigned used = 0;
    while (used < cap) {
        int n = ciel_read(fd, (uint8_t *)data+used, cap-used);
        if (n <= 0)
            break;
        used += n;
    }
    ciel_close(fd);
    return used;
}

void sound_init(void)
{
    char path[CIEL_PATH_MAX];
    if (!ciel_path(CIEL_APP_BUNDLE, "assets/theme.mid", path, sizeof(path)))
        song_size = load(path, song, sizeof(song));
}

void sound_stop(void)
{
    if (audio >= 0)
        ciel_audio_control(audio, CIEL_AUDIO_CLOSE);
    audio = -1;
    pending = tail = 0;
    effects_reset();
}

void sound(unsigned patch, unsigned key, unsigned ms)
{
    if (audio >= 0)
        midi_effect(&player, patch, key, 112, ms);
}

bool sound_tick(void)
{
    if (audio < 0)
        return false;
    if (tail && !--tail) {
        sound_stop();
        return false;
    }
    int queued = ciel_audio_control(audio, CIEL_AUDIO_QUEUED);
    /* Two AC'97 periods. Never block game input waiting for the mixer. */
    while (queued >= 0 && queued < 4096) {
        if (!pending) {
            midi_render(&player, pcm, 512, tail ? 0 : music, effects);
            effects_mix(pcm, 512, effects);
            pending = 512;
        }
        int sent = ciel_pcm_write(audio, pcm+2*(512-pending), pending);
        if (sent <= 0)
            break;
        pending -= sent;
        queued += sent;
    }
    return true;
}

void sound_start(bool restart)
{
    if (restart) {
        sound_stop();
        player.bank = NULL;
    }
    if (audio >= 0 || muted || (!music && !effects) || !song_size ||
        ciel_audio_control(0, CIEL_AUDIO_AVAILABLE) <= 0)
        return;
    if (!bank.count) {
        int fd = ciel_open("/system/sounds/sky.sf2");
        uint64_t size = 0;
        if (fd < 0 || ciel_file_size(fd, &size) || !size || size > 4*1024*1024) {
            if (fd >= 0)
                ciel_close(fd);
            return;
        }
        uint8_t *data = malloc((size_t)size);
        unsigned used = 0;
        while (data && used < (unsigned)size) {
            int n = ciel_read(fd, data+used, (unsigned)size-used);
            if (n <= 0)
                break;
            used += n;
        }
        ciel_close(fd);
        if (!data || used != (unsigned)size || !midi_bank_open(&bank, data, used)) {
            free(data);
            return;
        }
        bank_data = data;
    }
    audio = ciel_audio_open(MIDI_RATE);
    if (audio < 0)
        return;
    if (!player.bank && !midi_open(&player, &bank, song, song_size, true)) {
        song_size = 0;
        sound_stop();
        return;
    }
    sound_tick();
}

void sound_finish(bool won)
{
    if (arcade_state()->continuous)
        cue(won ? VICTORY : FINISH);
    else {
        sound(4, won ? 76 : 45, 470);
        sound(8, won ? 83 : 52, 290);
    }
    tail = 32;
}
