#include <assert.h>
#include <midi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t song[4096];
static int16_t samples[512];
static midi_bank_t bank;
static midi_player_t player;

static uint8_t *load_alloc(const char *path, size_t *out_size)
{
    FILE *f = fopen(path, "rb");
    assert(f);
    assert(!fseek(f, 0, SEEK_END));
    long len = ftell(f);
    assert(len > 0 && !fseek(f, 0, SEEK_SET));
    uint8_t *buf = malloc((size_t)len);
    assert(buf);
    assert(fread(buf, 1, (size_t)len, f) == (size_t)len);
    fclose(f);
    *out_size = (size_t)len;
    return buf;
}

static size_t load(const char *path, void *data, size_t size)
{
    FILE *f = fopen(path, "rb");
    assert(f);
    size_t n = fread(data, 1, size, f);
    assert(n && feof(f));
    fclose(f);
    return n;
}

static unsigned peak(void)
{
    int highest = 0;
    for (unsigned i = 0; i < 512; i++)
        if (abs(samples[i]) > highest)
            highest = abs(samples[i]);
    return highest;
}

static void timing(void)
{
    /* One beat at the default tempo followed by a running-status note
     * off. Split the render immediately before the event boundary. */
    uint8_t data[] = {
        'M','T','h','d', 0,0,0,6, 0,0, 0,1, 0,96,
        'M','T','r','k', 0,0,0,11, 0,0x90,69,100, 96,69,0, 0,255,47,0
    };
    assert(midi_open(&player, &bank, data, sizeof(data), false));
    for (int n = MIDI_RATE/2; n; ) {
        int frames = n > 256 ? 256 : n;
        midi_render(&player, samples, frames, 0, 100);
        assert(!peak() && !player.ended);
        n -= frames;
    }
    midi_render(&player, samples, 256, 0, 100);
    assert(player.ended && !player.error && !peak());
    midi_effect(&player, 8, 72, 100, 20);
    midi_render(&player, samples, 256, 0, 100);
    assert(peak() > 100);
    for (unsigned i = 0; i < MIDI_RATE/256; i++)
        midi_render(&player, samples, 256, 0, 100);
    assert(!peak());
    data[23] = 0x40; /* Missing initial running status. */
    assert(midi_open(&player, &bank, data, sizeof(data), true));
    midi_render(&player, samples, 1, 100, 100);
    assert(player.error);
}

static void general_midi(void)
{
    /* All 128 GM melodic presets must produce sound cleanly. */
    for (unsigned prog = 0; prog < 128; prog++) {
        assert(bank.program_count[prog] >= 1);
        assert(midi_live(&player, &bank));
        midi_message(&player, 0xc0u | (prog << 8));
        midi_message(&player, 0x90u | (60u << 8) | (100u << 16));
        unsigned hi = 0;
        for (int b = 0; b < 8; b++) {
            midi_render(&player, samples, 256, 100, 0);
            if (peak() > hi)
                hi = peak();
        }
        assert(hi > 50 && hi < 32767);
    }

    /* Multi-zone split check on Distortion Guitar (program 30). */
    assert(bank.program_count[30] >= 3);
    assert(midi_live(&player, &bank));
    midi_message(&player, 0xc0u | (30u << 8));
    midi_message(&player, 0x90u | (40u << 8) | (110u << 16));
    const midi_patch_t *low_zone = player.voices[0].patch;
    assert(low_zone && low_zone->filter_fc < 12100);
    midi_message(&player, 0x90u | (74u << 8) | (110u << 16));
    const midi_patch_t *high_zone = NULL;
    for (unsigned i = 0; i < MIDI_VOICES; i++)
        if (player.voices[i].patch && player.voices[i].key == 74)
            high_zone = player.voices[i].patch;
    assert(high_zone && low_zone != high_zone);

    /* Multi-layer stereo & SVF lowpass filter check on Piano (program 0) and Synth Bass 1 (38). */
    assert(midi_live(&player, &bank));
    midi_message(&player, 0x90u | (60u << 8) | (110u << 16));
    unsigned layers = 0;
    for (unsigned i = 0; i < MIDI_VOICES; i++)
        if (player.voices[i].patch) {
            assert(player.voices[i].filtered);
            layers++;
        }
    assert(layers >= 2);
    assert(midi_live(&player, &bank));
    midi_message(&player, 0xc0u | (38u << 8));
    midi_message(&player, 0x90u | (36u << 8) | (110u << 16));
    assert(player.voices[0].patch && player.voices[0].filtered);
    int32_t a1_start = player.voices[0].a1;
    for (int b = 0; b < 16; b++)
        midi_render(&player, samples, 256, 100, 0);
    assert(player.voices[0].patch && player.voices[0].filtered && player.voices[0].a1 > a1_start);

    /* All 47 GM percussion keys (35-81) on channel 9 (GM channel 10). */
    assert(bank.drum_count >= 47);
    for (unsigned key = 35; key <= 81; key++) {
        assert(midi_live(&player, &bank));
        midi_message(&player, 0x99u | (key << 8) | (110u << 16));
        /* One-shot drum hits ignore immediate note-off and still ring out. */
        midi_message(&player, 0x89u | (key << 8));
        midi_render(&player, samples, 256, 100, 0);
        assert(peak() > 50 && peak() < 32767);
    }

    /* Hi-hat exclusive choke group: closed hi-hat (42) chokes open hi-hat (46). */
    assert(midi_live(&player, &bank));
    midi_message(&player, 0x99u | (46u << 8) | (110u << 16));
    assert(player.voices[0].patch && player.voices[0].patch->exclusive != 0);
    midi_message(&player, 0x99u | (42u << 8) | (110u << 16));
    midi_render(&player, samples, 256, 100, 0);
    for (unsigned i = 0; i < MIDI_VOICES; i++)
        assert(!(player.voices[i].patch && player.voices[i].key == 46));

    /* Pitch bend (0xE0) shifts active voice step up and down cleanly. */
    assert(midi_live(&player, &bank));
    midi_message(&player, 0xc0u | (30u << 8));
    midi_message(&player, 0x90u | (52u << 8) | (100u << 16));
    uint32_t center = player.voices[0].step;
    midi_message(&player, 0xe0u | (127u << 8) | (127u << 16));
    uint32_t up = player.voices[0].step;
    midi_message(&player, 0xe0u);
    uint32_t down = player.voices[0].step;
    assert(up > center && down < center);

    /* Sustain pedal (CC 64) holds released notes until pedal up. */
    assert(midi_live(&player, &bank));
    midi_message(&player, 0xc0u | (48u << 8));
    midi_message(&player, 0xb0u | (64u << 8) | (127u << 16));
    midi_message(&player, 0x90u | (60u << 8) | (100u << 16));
    midi_message(&player, 0x80u | (60u << 8));
    assert(player.voices[0].sustained);
    midi_render(&player, samples, 256, 100, 0);
    assert(peak() > 50);
    midi_message(&player, 0xb0u | (64u << 8) | (0u << 16));
    assert(!player.voices[0].sustained);
    /* CC 120 All Sounds Off silences rapidly. */
    midi_message(&player, 0xb0u | (120u << 8));
    midi_render(&player, samples, 256, 100, 0);
    assert(!player.voices[0].patch);
}

int main(int argc, char **argv)
{
    assert(argc >= 5);
    size_t bytes = 0;
    uint8_t *bank_data = load_alloc(argv[1], &bytes);
    for (size_t i = 0; i < bytes; i++)
        assert(!midi_bank_open(&bank, bank_data, i));
    assert(midi_bank_open(&bank, bank_data, bytes) && bank.count == 129);
    timing();
    general_midi();
    for (int i = 2; i < argc; i++) {
        size_t n = load(argv[i], song, sizeof(song));
        assert(!midi_open(&player, &bank, song, n-1, true));
        assert(midi_open(&player, &bank, song, n, true));
        unsigned last = 0, loops = 0;
        bool stereo = false;
        for (int j = 0; j < MIDI_RATE*36/256; j++) {
            midi_render(&player, samples, 256, 100, 0);
            assert(!player.error && !player.ended && peak() < 32767);
            if (player.tick < last)
                loops++;
            last = player.tick;
            for (int k = 0; k < 512; k += 2)
                stereo |= samples[k] != samples[k+1];
        }
        assert(stereo && loops);
    }
    free(bank_data);
    puts("Sky GM SF2 bounds, 128 GM presets, 47 drums, bend/sustain, timing and stereo loops: OK");
}
