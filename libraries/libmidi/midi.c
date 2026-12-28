#include <midi.h>
#include <string.h>

enum { ATTACK, DECAY, HOLD, RELEASE, FX = 16 };

static void ramp(midi_voice_t *v, unsigned stage, int to, int frames)
{
    v->stage = stage;
    /* Eight fractional bits keep long, quiet release tails smooth. */
    v->target = to << 8;
    int diff = v->target-v->level;
    v->slope = diff/frames;
    if (!v->slope)
        v->slope = diff < 0 ? -1 : 1;
}

static void release(midi_voice_t *v)
{
    if (v->patch && v->stage != RELEASE)
        ramp(v, RELEASE, 0, v->patch->release);
}

static void note(midi_player_t *p, unsigned ch, unsigned program, unsigned key,
                 unsigned velocity, unsigned life)
{
    /* Semitone ratios, Q16. The samples run at half the output rate. */
    static const uint32_t pitch[] = {
        65536, 69433, 73562, 77936, 82570, 87480, 92682, 98193, 104032, 110218, 116772, 123715
    };
    midi_voice_t *slot = p->voices;
    for (unsigned i = 0; i < MIDI_VOICES; i++) {
        midi_voice_t *v = &p->voices[i];
        if (v->patch && v->channel == ch && v->key == key)
            release(v);
        if (!v->patch || (slot->patch && v->level < slot->level))
            slot = v;
    }
    if (!velocity)
        return;
    const midi_patch_t *patch = p->bank->patches;
    for (unsigned i = 0; i < p->bank->count; i++)
        if (p->bank->patches[i].program == program)
            patch = &p->bank->patches[i];
    int relative = (int)key-patch->root+132;
    int octave = relative/12-12;
    unsigned step = pitch[relative%12];
    step = octave < 0 ? step >> -octave : step << octave;
    *slot = (midi_voice_t){.patch=patch, .step=step,
                           .key=key, .velocity=velocity, .channel=ch, .life=life};
    ramp(slot, ATTACK, 32767, patch->attack);
}

void midi_effect(midi_player_t *p, unsigned program, unsigned key,
                 unsigned velocity, unsigned ms)
{
    if (p && p->bank && key < 128 && velocity <= 127 && ms && ms <= 60000)
        note(p, FX, program, key, velocity, ms*MIDI_RATE/1000);
}

static unsigned be16(const uint8_t *p) { return p[0]*256u+p[1]; }
static unsigned be32(const uint8_t *p) { return be16(p)*65536u+be16(p+2); }

static bool vlq(midi_track_t *t, unsigned *value)
{
    *value = 0;
    for (int i = 0; i < 4 && t->pos < t->end; i++) {
        uint8_t b = *t->pos++;
        *value = (*value << 7) | (b & 127);
        if (!(b & 128))
            return true;
    }
    return false;
}

static bool delta(midi_track_t *t)
{
    unsigned ticks;
    if (!vlq(t, &ticks) || ticks >= UINT32_MAX-t->tick)
        return false;
    t->tick += ticks;
    return true;
}

static bool rewind_tracks(midi_player_t *p)
{
    memset(p->program, 0, sizeof(p->program));
    memset(p->volume, 100, sizeof(p->volume));
    memset(p->pan, 64, sizeof(p->pan));
    p->tempo = 500000;
    p->tick = 0;
    for (unsigned i = 0; i < p->count; i++) {
        midi_track_t *t = &p->tracks[i];
        t->pos = t->start;
        t->tick = t->status = 0;
        if (!delta(t))
            return false;
    }
    return true;
}

bool midi_open(midi_player_t *p, const midi_bank_t *bank, const void *smf, size_t n, bool loop)
{
    const uint8_t *s = smf;
    if (!p || !bank || !bank->count || !s || n < 14 || memcmp(s, "MThd", 4) ||
        be32(s+4) != 6 || be16(s+8) > 1 || !be16(s+10) || be16(s+10) > MIDI_TRACKS ||
        (!be16(s+8) && be16(s+10) != 1) || !be16(s+12) || (s[12]&128))
        return false;
    *p = (midi_player_t){.bank=bank, .division=be16(s+12), .count=be16(s+10), .loop=loop};
    s += 14;
    n -= 14;
    for (unsigned i = 0; i < p->count; i++) {
        if (n < 8 || memcmp(s, "MTrk", 4) || be32(s+4) > n-8)
            return false;
        size_t bytes = be32(s+4);
        p->tracks[i].start = s+8;
        s += bytes+8;
        n -= bytes+8;
        p->tracks[i].end = s;
    }
    return rewind_tracks(p);
}

static bool event(midi_player_t *p, midi_track_t *t)
{
    if (t->pos == t->end)
        return false;
    unsigned status = t->status;
    if (*t->pos & 128)
        status = *t->pos++;
    if (status >= 0xf0) {
        t->status = 0;
        if (status != 0xff && status != 0xf0 && status != 0xf7)
            return false;
        if (t->pos == t->end)
            return false;
        unsigned type = status == 0xff ? *t->pos++ : 256, bytes;
        if (!vlq(t, &bytes) || bytes > (size_t)(t->end-t->pos))
            return false;
        if (type == 0x2f) {
            t->tick = UINT32_MAX;
            return bytes == 0;
        }
        if (type == 0x51) {
            if (bytes != 3)
                return false;
            p->tempo = t->pos[0]*65536u + be16(t->pos+1);
            if (!p->tempo)
                return false;
        }
        t->pos += bytes;
    } else {
        t->status = status;
        unsigned op = status >> 4, ch = status & 15;
        if (!status || t->end-t->pos < (op == 12 || op == 13 ? 1 : 2))
            return false;
        unsigned a = *t->pos++, b = op == 12 || op == 13 ? 0 : *t->pos++;
        if ((a|b) & 128)
            return false;
        if (op == 8 || op == 9)
            note(p, ch, p->program[ch], a, op == 8 ? 0 : b, 0);
        else if (op == 12)
            p->program[ch] = a;
        else if (op == 11 && a == 7)
            p->volume[ch] = b;
        else if (op == 11 && a == 10)
            p->pan[ch] = b;
        else if (op == 11 && a == 123)
            for (unsigned i = 0; i < MIDI_VOICES; i++)
                if (p->voices[i].channel == ch)
                    release(&p->voices[i]);
    }
    return delta(t);
}

static void end_notes(midi_player_t *p)
{
    for (unsigned i = 0; i < MIDI_VOICES; i++)
        if (p->voices[i].channel != FX)
            release(&p->voices[i]);
}

/* Merge the tracks by absolute tick. Carry fractional frames even across
 * tempo changes and loop points. Bound work on malformed zero-time songs. */
static bool schedule(midi_player_t *p)
{
    for (unsigned budget = 0; budget < 512; budget++) {
        midi_track_t *next = NULL;
        for (unsigned i = 0; i < p->count; i++) {
            midi_track_t *t = &p->tracks[i];
            if (t->tick != UINT32_MAX && (!next || t->tick < next->tick))
                next = t;
        }
        if (!next) {
            end_notes(p);
            if (!p->loop || !p->tick) {
                p->ended = true;
                return true;
            }
            if (!rewind_tracks(p))
                return false;
        } else if (next->tick > p->tick) {
            uint64_t units = (uint64_t)p->division * 1000000;
            uint64_t us = (uint64_t)(next->tick-p->tick)*p->tempo;
            p->wait = (us/units)*MIDI_RATE;
            uint64_t sub = (us%units)*MIDI_RATE + p->fraction;
            p->wait += sub/units;
            p->fraction = sub%units;
            p->tick = next->tick;
            if (p->wait)
                return true;
        } else if (!event(p, next))
            return false;
    }
    return false;
}

static int sample(const uint8_t *wave, unsigned index)
{
    wave += 2*index;
    return (int16_t)(wave[0] | wave[1]<<8);
}

static int voice(midi_voice_t *v)
{
    const midi_patch_t *patch = v->patch;
    if (v->life && !--v->life)
        release(v);
    if (v->stage != HOLD) {
        v->level += v->slope;
        if (v->slope < 0 ? v->level <= v->target : v->level >= v->target) {
            v->level = v->target;
            if (v->stage == RELEASE) {
                v->patch = NULL;
                return 0;
            }
            if (v->stage == ATTACK)
                ramp(v, DECAY, patch->sustain, patch->decay);
            else
                v->stage = HOLD;
        }
    }
    unsigned index = v->phase >> 16;
    int mix = (v->phase >> 8) & 255;
    int a = sample(patch->wave, index);
    int b = sample(patch->wave, index+1 == patch->end ? patch->loop : index+1);
    v->phase += v->step;
    if ((v->phase >> 16) >= patch->end) {
        uint32_t length = (unsigned)(patch->end-patch->loop) << 16;
        v->phase = ((uint32_t)patch->loop << 16) +
                   (v->phase-((uint32_t)patch->end << 16))%length;
    }
    return ((a+((b-a)*mix >> 8))*(v->level >> 8) >> 15)*v->velocity >> 7;
}

static int16_t clip(int x) { return x > 32767 ? 32767 : x < -32768 ? -32768 : x; }

void midi_render(midi_player_t *p, int16_t *out, unsigned frames, unsigned music, unsigned effects)
{
    int song = music > 100 ? 100 : (int)music;
    int fx = effects > 100 ? 100 : (int)effects;
    while (frames--) {
        if (!p->ended && !p->wait && !schedule(p)) {
            p->error = p->ended = true;
            end_notes(p);
        }
        if (p->wait)
            p->wait--;
        int left = 0, right = 0;
        for (unsigned i = 0; i < MIDI_VOICES; i++) {
            midi_voice_t *v = &p->voices[i];
            if (!v->patch)
                continue;
            unsigned ch = v->channel;
            int value = voice(v);
            if (ch == FX) {
                left += value*fx;
                right += value*fx;
            } else {
                int pan = p->pan[ch];
                value = (value*p->volume[ch] >> 7)*song;
                left += value*(128-pan) >> 6;
                right += value*pan >> 6;
            }
        }
        *out++ = clip(left/260);
        *out++ = clip(right/260);
    }
}
