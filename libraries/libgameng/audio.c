#include "internal.h"

#ifdef GAMENG_HOST

void gameng_audio_play_phrase(const gameng_phrase_t *phrase) { (void)phrase; }
void gameng_audio_play_sweep(const gameng_sweep_t *sweep) { (void)sweep; }
bool gameng_audio_stream(void) { return false; }
void gameng_audio_quiet(void) {}

#else

#include <midi.h>
#include <stdlib.h>

typedef struct {
    int remaining;
    int duration;
    int pitch;
    int glide;
    int level;
    int noise;
    uint32_t phase;
    uint32_t seed;
} sweep_voice_t;

static midi_bank_t bank;
static midi_player_t player;
static int channel = -1;
static int block, note_index, remaining, pending;
static int16_t samples[512];
static gameng_phrase_t active_phrase;
static bool has_phrase;
static uint32_t rustle_rng = 931u;
static int hiss, prev_noise;
static sweep_voice_t voices[2];

static bool load_bank(void)
{
    int fd = ciel_open("/system/sounds/sky.sf2");
    if (fd < 0)
        return false;
    uint64_t size = 0;
    if (ciel_file_size(fd, &size) || !size || size > 4u * 1024u * 1024u) {
        ciel_close(fd);
        return false;
    }
    uint8_t *data = malloc((size_t)size);
    unsigned used = 0;
    while (data && used < (unsigned)size) {
        int n = ciel_read(fd, data + used, (unsigned)size - used);
        if (n <= 0)
            break;
        used += (unsigned)n;
    }
    ciel_close(fd);
    if (data && used == (unsigned)size && midi_bank_open(&bank, data, used))
        return true;
    free(data);
    return false;
}

static bool open_channel(bool need_bank)
{
    if (channel < 0) {
        channel = ciel_audio_open(MIDI_RATE);
        if (channel < 0)
            return false;
    }
    if (need_bank && !bank.count) {
        if (!load_bank())
            return false;
        midi_live(&player, &bank);
    } else if (need_bank && !player.bank) {
        midi_live(&player, &bank);
    }
    return true;
}

void gameng_audio_quiet(void)
{
    if (channel >= 0)
        ciel_audio_control(channel, CIEL_AUDIO_CLOSE);
    channel = -1;
    remaining = pending = block = note_index = hiss = 0;
    has_phrase = false;
    voices[0].remaining = voices[1].remaining = 0;
}

void gameng_audio_play_phrase(const gameng_phrase_t *phrase)
{
    if (!phrase || !phrase->keys[0])
        return;
    if (!open_channel(true)) {
        gameng_audio_quiet();
        return;
    }
    active_phrase = *phrase;
    has_phrase = true;
    block = note_index = 0;
    hiss = phrase->noise;
}

void gameng_audio_play_sweep(const gameng_sweep_t *sweep)
{
    if (!sweep || sweep->duration_ms <= 0)
        return;
    if (!open_channel(false))
        return;
    int frames = gameng_max(1, sweep->duration_ms * MIDI_RATE / 1000);
    unsigned slot = voices[0].remaining > voices[1].remaining ? 1u : 0u;
    voices[slot] = (sweep_voice_t){
        .duration = frames,
        .remaining = frames,
        .pitch = sweep->start_hz * 65536,
        .glide = (sweep->end_hz - sweep->start_hz) * 65536 / frames,
        .level = sweep->level,
        .noise = sweep->noise,
        .seed = 83u,
    };
}

static bool voices_active(void)
{
    return voices[0].remaining > 0 || voices[1].remaining > 0;
}

static void render_block(void)
{
    if (has_phrase) {
        if (note_index < 5 && active_phrase.keys[note_index] &&
            block == note_index * active_phrase.spacing) {
            midi_effect(&player, active_phrase.program,
                        active_phrase.keys[note_index++],
                        active_phrase.velocity, active_phrase.length);
            int release = active_phrase.program == 8 ? 46 :
                          active_phrase.program == 4 ? 24 : 13;
            remaining = gameng_max(remaining, active_phrase.length / 11 + release);
        }
        midi_render(&player, samples, 256, 0, 85);
        for (int i = 0; i < 256 && hiss; i++) {
            rustle_rng = rustle_rng * 1664525u + 1013904223u;
            int value = (int)(rustle_rng >> 24) - 128;
            int rustle = (value - prev_noise) * hiss / 3;
            prev_noise = value;
            if (!(i & 31))
                hiss--;
            for (int ch = 0; ch < 2; ch++)
                samples[i * 2 + ch] = (int16_t)gameng_clamp(samples[i * 2 + ch] + rustle, -32768, 32767);
        }
        block++;
        if (remaining > 0)
            remaining--;
        if (!remaining && note_index >= 5)
            has_phrase = false;
    } else {
        for (int i = 0; i < 512; i++)
            samples[i] = 0;
    }

    if (voices_active()) {
        for (int i = 0; i < 256; i++) {
            int mix = 0;
            for (int j = 0; j < 2; j++) {
                sweep_voice_t *v = &voices[j];
                if (v->remaining <= 0)
                    continue;
                int age = v->duration - v->remaining;
                int env = gameng_min(age * 8, 256 * v->remaining / v->duration);
                v->phase += (uint32_t)v->pitch / MIDI_RATE;
                v->pitch += v->glide;
                v->seed = v->seed * 1664525u + 1013904223u;
                int t = (int)((v->phase >> 7) & 511u);
                int wave = (t < 256 ? t : 511 - t) - 128;
                int noise = (int)(v->seed >> 24) - 128;
                mix += (wave * v->level + noise * v->noise) * env / 256;
                v->remaining--;
            }
            for (int ch = 0; ch < 2; ch++)
                samples[i * 2 + ch] = (int16_t)gameng_clamp(samples[i * 2 + ch] + mix * 85 / 100, -32768, 32767);
        }
    }
}

bool gameng_audio_stream(void)
{
    if (channel < 0)
        return false;
    int queued = ciel_audio_control(channel, CIEL_AUDIO_QUEUED);
    bool work = has_phrase && (remaining > 0 || !block);
    bool busy = work || voices_active() || pending > 0;
    if (queued < 0 || (!queued && !busy)) {
        gameng_audio_quiet();
        return false;
    }
    while (queued < 1536 && busy) {
        if (!pending) {
            render_block();
            pending = 256;
        }
        int sent = ciel_pcm_write(channel, samples + 2 * (256 - pending), (unsigned)pending);
        if (sent <= 0) {
            gameng_audio_quiet();
            return false;
        }
        pending -= sent;
        queued += sent;
        work = has_phrase && (remaining > 0 || !block);
        busy = work || voices_active() || pending > 0;
    }
    ciel_audio_control(channel, CIEL_AUDIO_DRAIN);
    return true;
}

#endif
