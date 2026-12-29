#include "table.h"
#include <midi.h>
#include <stdlib.h>

/* Short phrases in 256-frame blocks. No looping track or idle audio owner. */
typedef struct {
    uint8_t program, velocity, length, spacing, keys[5];
} phrase_t;

static const phrase_t score[] = {
    [PICK_UP]    = {45, 67, 28, 0, {74}},
    [PUT_DOWN]   = {45, 87, 32, 0, {57}},
    [DRAW]       = {45, 74, 34, 0, {64}},
    [FAN]        = {45, 64, 24, 3, {55,59,62,67}},
    [FOUNDATION] = {8, 102, 90, 6, {72,79}},
    [SHUFFLE]    = {12, 65, 32, 3, {65,60,62,57}},
    [PAIR]       = {8, 104, 100, 5, {76,81}},
    [HINT]       = {4, 86, 90, 6, {67,72}},
    [STEP]       = {12, 65, 25, 0, {43}},
    [SHOVE]      = {116, 98, 82, 0, {38}},
    [DOCK]       = {12, 110, 85, 5, {60,67,76}},
    [REVEAL]     = {12, 83, 30, 0, {69}},
    [MARK]       = {45, 96, 36, 3, {64,72}},
    [BLAST]      = {116, 122, 126, 5, {34,29}},
    [CHESS_MOVE] = {12, 100, 32, 0, {50}},
    [CAPTURE]    = {12, 115, 49, 4, {58,42}},
    [CHECK]      = {4, 114, 110, 8, {64,70}},
    [BACK]       = {45, 73, 36, 4, {67,60}},
    [WIN]        = {8, 112, 160, 8, {67,72,76,79,84}}
};

static midi_bank_t bank;
static midi_player_t player;
static int channel = -1, block, note, remaining, pending;
static int16_t samples[512];
static const phrase_t *phrase;
static unsigned noise = 931;
static int hiss, previous;

static bool load_bank(void)
{
    int fd = ciel_open("/system/sounds/sky.sf2");
    if (fd < 0)
        return false;
    uint64_t size = 0;
    if (ciel_file_size(fd, &size) || !size || size > 4*1024*1024) {
        ciel_close(fd);
        return false;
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
    if (data && used == (unsigned)size && midi_bank_open(&bank, data, used))
        return true;
    free(data);
    return false;
}

void quiet(void)
{
    if (channel >= 0)
        ciel_audio_control(channel, CIEL_AUDIO_CLOSE);
    channel = -1;
    remaining = pending = 0;
}

void play_effect(enum effect effect)
{
    if (channel < 0) {
        channel = ciel_audio_open(MIDI_RATE);
        if (channel < 0)
            return;
        if (!bank.count && !load_bank()) {
            quiet();
            return;
        }
        midi_live(&player, &bank);
    }
    phrase = &score[effect];
    block = note = 0;
    hiss = effect == BLAST ? 90 : effect == FAN || effect == SHUFFLE ? 34 :
           effect == DRAW || effect == SHOVE ? 26 : effect == PUT_DOWN ? 17 : 0;
}

static void render(void)
{
    if (note < 5 && phrase->keys[note] && block == note*phrase->spacing) {
        midi_effect(&player, phrase->program, phrase->keys[note++], phrase->velocity, phrase->length);
        /* Leave the sampled instrument's release intact. */
        remaining = max(remaining, phrase->length/11 + (phrase->program == 8 ? 46 :
                        phrase->program == 4 ? 24 : 13));
    }
    midi_render(&player, samples, 256, 0, 85);
    /* Differenced noise gives paper a dry edge, separate from the note. */
    for (int i = 0; i < 256 && hiss; i++) {
        noise = noise*1664525u+1013904223u;
        int value = (int)(noise>>24)-128;
        int rustle = (value-previous)*hiss/3;
        previous = value;
        if (!(i%32))
            hiss--;
        for (int j = i*2; j < i*2+2; j++)
            samples[j] = max(-32768, min(32767, samples[j]+rustle));
    }
    block++;
    remaining--;
}

bool stream_effects(void)
{
    if (channel < 0)
        return false;
    int queued = ciel_audio_control(channel, CIEL_AUDIO_QUEUED);
    if (queued < 0 || (!queued && !remaining && !pending && block)) {
        quiet();
        return false;
    }
    while (queued < 1536 && (pending || remaining || !block)) {
        if (!pending) {
            render();
            pending = 256;
        }
        int sent = ciel_pcm_write(channel, samples+2*(256-pending), pending);
        if (sent <= 0) {
            quiet();
            return false;
        }
        pending -= sent;
        queued += sent;
    }
    /* Submit short periods immediately, including the last partial one. */
    ciel_audio_control(channel, CIEL_AUDIO_DRAIN);
    return true;
}
