#include <assert.h>
#include <midi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t bank_data[80*1024], song[4096];
static int16_t samples[512];
static midi_bank_t bank;
static midi_player_t player;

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

int main(int argc, char **argv)
{
    assert(argc >= 2);
    size_t bytes = load(argv[1], bank_data, sizeof(bank_data));
    for (size_t i = 0; i < bytes; i++)
        assert(!midi_bank_open(&bank, bank_data, i));
    assert(midi_bank_open(&bank, bank_data, bytes) && bank.count == 13);
    timing();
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
    puts("Sky SF2 bounds, MIDI timing, malformed input, effects and stereo loops: OK");
}
