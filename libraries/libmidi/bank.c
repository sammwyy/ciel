#include <midi.h>
#include <string.h>
#include "internal.h"

typedef struct {
    const uint8_t *data;
    size_t size;
} span_t;

typedef struct {
    int start_off, end_off, loop_start_off, loop_end_off;
    int delay, attack, hold, decay, sustain, release;
    int mod_attack, mod_hold, mod_decay, mod_sustain, mod_release;
    int filter_fc, filter_q, mod_env_fc, mod_env_pitch;
    int mod_lfo_delay, mod_lfo_freq, mod_lfo_pitch, mod_lfo_fc, mod_lfo_vol;
    int atten, coarse, fine, pan, scale_tuning;
    int mode, root, exclusive;
    uint8_t lo_key, hi_key, lo_vel, hi_vel;
    bool has_root;
} gen_state_t;

static unsigned le16(const uint8_t *p) { return p[0] | (unsigned)p[1] << 8; }
static unsigned le32(const uint8_t *p) { return le16(p) | le16(p+2) << 16; }

static span_t find(span_t s, const char *tag, const char *type)
{
    while (s.size >= 8) {
        size_t n = le32(s.data+4);
        if (n > s.size-8)
            break;
        const uint8_t *body = s.data+8;
        if (!memcmp(s.data, tag, 4)) {
            if (!type)
                return (span_t){body, n};
            if (n >= 4 && !memcmp(body, type, 4))
                return (span_t){body+4, n-4};
        }
        size_t skip = 8+n+(n&1);
        if (skip > s.size)
            break;
        s.data += skip;
        s.size -= skip;
    }
    return (span_t){0};
}

static const uint8_t *record(span_t s, unsigned index, unsigned width)
{
    return index < s.size/width ? s.data + index*width : NULL;
}

static uint32_t tc_to_frames(int tc, uint32_t min_frames, uint32_t max_frames)
{
    if (tc <= -11900)
        return min_frames;
    if (tc > 7200)
        tc = 7200;
    uint64_t f = ((uint64_t)MIDI_RATE * midi_pow2_cents(tc)) >> 16;
    if (f < min_frames)
        f = min_frames;
    if (f > max_frames)
        f = max_frames;
    return (uint32_t)f;
}

static uint16_t tc_to_blocks(int tc, uint16_t min_b, uint16_t max_b)
{
    uint32_t f = tc_to_frames(tc, (uint32_t)min_b * 16u, (uint32_t)max_b * 16u);
    uint32_t b = (f + 8u) >> 4;
    if (b < min_b) b = min_b;
    if (b > max_b) b = max_b;
    return (uint16_t)b;
}

static void gen_defaults(gen_state_t *g)
{
    *g = (gen_state_t){
        .delay = -12000, .attack = -12000, .hold = -12000,
        .decay = -12000, .sustain = 0, .release = -12000,
        .mod_attack = -12000, .mod_hold = -12000, .mod_decay = -12000,
        .mod_sustain = 0, .mod_release = -12000,
        .filter_fc = 13500, .filter_q = 0,
        .mod_lfo_delay = -12000, .mod_lfo_freq = 0,
        .scale_tuning = 100,
        .lo_key = 0, .hi_key = 127, .lo_vel = 0, .hi_vel = 127,
    };
}

static void gen_zero(gen_state_t *g)
{
    *g = (gen_state_t){
        .lo_key = 0, .hi_key = 127, .lo_vel = 0, .hi_vel = 127,
    };
}

static void apply_gen(gen_state_t *g, unsigned op, int val, bool additive)
{
    switch (op) {
    case 0: g->start_off += val; break;
    case 1: g->end_off += val; break;
    case 2: g->loop_start_off += val; break;
    case 3: g->loop_end_off += val; break;
    case 4: g->start_off += val * 32768; break;
    case 5: g->mod_lfo_pitch = additive ? g->mod_lfo_pitch + val : val; break;
    case 7: g->mod_env_pitch = additive ? g->mod_env_pitch + val : val; break;
    case 8: g->filter_fc = additive ? g->filter_fc + val : val; break;
    case 9: g->filter_q = additive ? g->filter_q + val : val; break;
    case 10: g->mod_lfo_fc = additive ? g->mod_lfo_fc + val : val; break;
    case 11: g->mod_env_fc = additive ? g->mod_env_fc + val : val; break;
    case 12: g->end_off += val * 32768; break;
    case 13: g->mod_lfo_vol = additive ? g->mod_lfo_vol + val : val; break;
    case 17: g->pan = additive ? g->pan + val : val; break;
    case 21: g->mod_lfo_delay = additive ? g->mod_lfo_delay + val : val; break;
    case 22: g->mod_lfo_freq = additive ? g->mod_lfo_freq + val : val; break;
    case 26: g->mod_attack = additive ? g->mod_attack + val : val; break;
    case 27: g->mod_hold = additive ? g->mod_hold + val : val; break;
    case 28: g->mod_decay = additive ? g->mod_decay + val : val; break;
    case 29: g->mod_sustain = additive ? g->mod_sustain + val : val; break;
    case 30: g->mod_release = additive ? g->mod_release + val : val; break;
    case 33: g->delay = additive ? g->delay + val : val; break;
    case 34: g->attack = additive ? g->attack + val : val; break;
    case 35: g->hold = additive ? g->hold + val : val; break;
    case 36: g->decay = additive ? g->decay + val : val; break;
    case 37: g->sustain = additive ? g->sustain + val : val; break;
    case 38: g->release = additive ? g->release + val : val; break;
    case 43: {
        uint8_t lo = (uint8_t)(val & 0x7f), hi = (uint8_t)((val >> 8) & 0x7f);
        if (additive) {
            if (lo > g->lo_key) g->lo_key = lo;
            if (hi < g->hi_key) g->hi_key = hi;
        } else {
            g->lo_key = lo;
            g->hi_key = hi;
        }
        break;
    }
    case 44: {
        uint8_t lo = (uint8_t)(val & 0x7f), hi = (uint8_t)((val >> 8) & 0x7f);
        if (additive) {
            if (lo > g->lo_vel) g->lo_vel = lo;
            if (hi < g->hi_vel) g->hi_vel = hi;
        } else {
            g->lo_vel = lo;
            g->hi_vel = hi;
        }
        break;
    }
    case 45: g->loop_start_off += val * 32768; break;
    case 48: g->atten = additive ? g->atten + val : val; break;
    case 50: g->loop_end_off += val * 32768; break;
    case 51: g->coarse = additive ? g->coarse + val : val; break;
    case 52: g->fine = additive ? g->fine + val : val; break;
    case 54: if (!additive) g->mode = val & 3; break;
    case 56: g->scale_tuning = additive ? g->scale_tuning + val : val; break;
    case 57: if (!additive) g->exclusive = val; break;
    case 58:
        if (!additive && val >= 0 && val <= 127) {
            g->root = val;
            g->has_root = true;
        }
        break;
    default: break;
    }
}

static bool bag_range(span_t bags, span_t gens, unsigned bi, unsigned *g0, unsigned *g1)
{
    const uint8_t *b0 = record(bags, bi, 4);
    const uint8_t *b1 = record(bags, bi + 1, 4);
    if (!b0 || !b1)
        return false;
    *g0 = le16(b0);
    *g1 = le16(b1);
    return *g0 <= *g1 && *g1 <= gens.size / 4;
}

static int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

static bool load_inst(midi_bank_t *bank, span_t samples, span_t inst, span_t ib,
                      span_t ig, span_t sh, unsigned ins_idx, const gen_state_t *pdelta)
{
    const uint8_t *in0 = record(inst, ins_idx, 22);
    const uint8_t *in1 = record(inst, ins_idx + 1, 22);
    if (!in0 || !in1)
        return false;
    unsigned ib0 = le16(in0 + 20), ib1 = le16(in1 + 20);
    if (ib0 > ib1 || !record(ib, ib1, 4))
        return false;

    gen_state_t iglob;
    gen_defaults(&iglob);
    for (unsigned bi = ib0; bi < ib1; bi++) {
        unsigned g0, g1;
        if (!bag_range(ib, ig, bi, &g0, &g1))
            return false;
        int sample_id = -1;
        for (unsigned gi = g0; gi < g1; gi++) {
            const uint8_t *gp = record(ig, gi, 4);
            if (le16(gp) == 53)
                sample_id = (int)le16(gp + 2);
        }
        if (sample_id < 0) {
            if (bi == ib0) {
                for (unsigned gi = g0; gi < g1; gi++) {
                    const uint8_t *gp = record(ig, gi, 4);
                    apply_gen(&iglob, le16(gp), (int16_t)le16(gp + 2), false);
                }
            }
            continue;
        }
        gen_state_t z = iglob;
        for (unsigned gi = g0; gi < g1; gi++) {
            const uint8_t *gp = record(ig, gi, 4);
            apply_gen(&z, le16(gp), (int16_t)le16(gp + 2), false);
        }
        /* Merge additive preset deltas. */
        z.start_off += pdelta->start_off;
        z.end_off += pdelta->end_off;
        z.loop_start_off += pdelta->loop_start_off;
        z.loop_end_off += pdelta->loop_end_off;
        z.delay += pdelta->delay;
        z.attack += pdelta->attack;
        z.hold += pdelta->hold;
        z.decay += pdelta->decay;
        z.sustain += pdelta->sustain;
        z.release += pdelta->release;
        z.mod_attack += pdelta->mod_attack;
        z.mod_hold += pdelta->mod_hold;
        z.mod_decay += pdelta->mod_decay;
        z.mod_sustain += pdelta->mod_sustain;
        z.mod_release += pdelta->mod_release;
        z.filter_fc += pdelta->filter_fc;
        z.filter_q += pdelta->filter_q;
        z.mod_env_fc += pdelta->mod_env_fc;
        z.mod_env_pitch += pdelta->mod_env_pitch;
        z.mod_lfo_delay += pdelta->mod_lfo_delay;
        z.mod_lfo_freq += pdelta->mod_lfo_freq;
        z.mod_lfo_pitch += pdelta->mod_lfo_pitch;
        z.mod_lfo_fc += pdelta->mod_lfo_fc;
        z.mod_lfo_vol += pdelta->mod_lfo_vol;
        z.atten += pdelta->atten;
        z.coarse += pdelta->coarse;
        z.fine += pdelta->fine;
        z.pan += pdelta->pan;
        z.scale_tuning += pdelta->scale_tuning;
        if (pdelta->lo_key > z.lo_key) z.lo_key = pdelta->lo_key;
        if (pdelta->hi_key < z.hi_key) z.hi_key = pdelta->hi_key;
        if (pdelta->lo_vel > z.lo_vel) z.lo_vel = pdelta->lo_vel;
        if (pdelta->hi_vel < z.hi_vel) z.hi_vel = pdelta->hi_vel;
        if (z.lo_key > z.hi_key || z.lo_vel > z.hi_vel)
            continue;

        const uint8_t *s = record(sh, (unsigned)sample_id, 46);
        if (!s || (unsigned)sample_id + 1 >= sh.size / 46)
            return false;
        unsigned stype = le16(s + 44);
        if (stype & 0x8000u)
            return false;
        if (stype != 1 && stype != 2 && stype != 4)
            return false;
        uint32_t rate = le32(s + 36);
        if (rate < 4000 || rate > 96000)
            return false;

        int64_t start = (int64_t)le32(s + 20) + z.start_off;
        int64_t end = (int64_t)le32(s + 24) + z.end_off;
        int64_t lstart = (int64_t)le32(s + 28) + z.loop_start_off;
        int64_t lend = (int64_t)le32(s + 32) + z.loop_end_off;
        int64_t total_samples = (int64_t)(samples.size / 2);
        if (start < 0 || end <= start || end > total_samples)
            return false;

        unsigned mode = (unsigned)z.mode;
        if (mode == 2)
            mode = 0;
        if (mode == 1 || mode == 3) {
            if (lstart < start || lend <= lstart || lend > end)
                mode = 0;
        }
        if (mode == 0) {
            lstart = start;
            lend = end;
        }

        if (bank->zone_count >= MIDI_ZONES)
            return false;

        int root = z.has_root ? z.root : (s[40] <= 127 ? s[40] : 60);
        int fine = z.fine + (int8_t)s[41];
        int coarse = z.coarse;
        while (fine >= 100) { fine -= 100; coarse++; }
        while (fine <= -100) { fine += 100; coarse--; }
        coarse = clamp_int(coarse, -60, 60);

        int pan = clamp_int((z.pan * 64) / 500, -64, 63);
        /* EMU8000 / FluidSynth initialAttenuation convention: 0.4 * centibels. */
        int atten = clamp_int(z.atten, 0, 1440);
        int sust = clamp_int(z.sustain, 0, 1440);
        int msust = clamp_int(z.mod_sustain, 0, 1000);
        int excl = clamp_int(z.exclusive, 0, 127);
        int fc = clamp_int(z.filter_fc, 1500, 13500);
        int fq = clamp_int(z.filter_q, 0, 960);
        int scale = clamp_int(z.scale_tuning, 0, 200);

        uint32_t lfo_inc = (uint32_t)(((uint64_t)midi_pow2_cents(clamp_int(z.mod_lfo_freq, -16000, 4500)) * 389u) >> 16);
        if (lfo_inc < 1) lfo_inc = 1;
        if (lfo_inc > 16384) lfo_inc = 16384;

        midi_patch_t patch = {
            .wave = samples.data + 2 * (size_t)start,
            .loop = (uint32_t)(lstart - start),
            .loop_end = (uint32_t)(lend - start),
            .end = (uint32_t)(end - start),
            .decay = tc_to_frames(z.decay, 22, MIDI_RATE * 20u),
            .release = tc_to_frames(z.release, 22, MIDI_RATE * 10u),
            .sustain_att = midi_cb_to_att(sust),
            .rate = (uint16_t)rate,
            .delay = (uint16_t)(z.delay <= -11900 ? 0 : tc_to_frames(z.delay, 0, 65535u)),
            .attack = (uint16_t)tc_to_frames(z.attack, 1, 65535u),
            .hold = (uint16_t)(z.hold <= -11900 ? 0 : tc_to_frames(z.hold, 0, 65535u)),
            .gain = (uint16_t)midi_att_to_amp(midi_cb_to_att((atten * 2 + 2) / 5)),
            .mod_attack = tc_to_blocks(z.mod_attack, 0, 32767u),
            .mod_hold = z.mod_hold <= -11900 ? 0 : tc_to_blocks(z.mod_hold, 0, 32767u),
            .mod_decay = tc_to_blocks(z.mod_decay, 1, 32767u),
            .mod_release = tc_to_blocks(z.mod_release, 1, 32767u),
            .mod_sustain = (uint16_t)(((1000 - msust) * 32768) / 1000),
            .filter_q = (uint16_t)fq,
            .mod_lfo_delay = z.mod_lfo_delay <= -11900 ? 0 : tc_to_blocks(z.mod_lfo_delay, 0, 32767u),
            .mod_lfo_inc = (uint16_t)lfo_inc,
            .filter_fc = (int16_t)fc,
            .mod_env_fc = (int16_t)clamp_int(z.mod_env_fc, -12000, 12000),
            .mod_env_pitch = (int16_t)clamp_int(z.mod_env_pitch, -12000, 12000),
            .mod_lfo_pitch = (int16_t)clamp_int(z.mod_lfo_pitch, -12000, 12000),
            .mod_lfo_fc = (int16_t)clamp_int(z.mod_lfo_fc, -12000, 12000),
            .mod_lfo_vol = (int16_t)clamp_int(z.mod_lfo_vol, -960, 960),
            .lo_key = z.lo_key,
            .hi_key = z.hi_key,
            .lo_vel = z.lo_vel,
            .hi_vel = z.hi_vel,
            .root = (uint8_t)root,
            .mode = (uint8_t)mode,
            .exclusive = (uint8_t)excl,
            .scale_tuning = (uint8_t)scale,
            .coarse = (int8_t)coarse,
            .tune = (int8_t)fine,
            .pan = (int8_t)pan,
        };
        bank->patches[bank->zone_count++] = patch;
    }
    return true;
}

bool midi_bank_open(midi_bank_t *bank, const void *sf2, size_t size)
{
    const uint8_t *data = sf2;
    if (!bank || !data || size < 12 || memcmp(data, "RIFF", 4) ||
        memcmp(data+8, "sfbk", 4) || le32(data+4) != size-8)
        return false;
    span_t root = {data+12, size-12};
    span_t sdta = find(root, "LIST", "sdta"), pdta = find(root, "LIST", "pdta");
    span_t samples = find(sdta, "smpl", NULL);
    span_t ph = find(pdta, "phdr", NULL), pb = find(pdta, "pbag", NULL);
    span_t pg = find(pdta, "pgen", NULL), inst = find(pdta, "inst", NULL);
    span_t ib = find(pdta, "ibag", NULL), ig = find(pdta, "igen", NULL);
    span_t sh = find(pdta, "shdr", NULL);
    if (!samples.size || (samples.size & 1) || ph.size < 76 || ph.size % 38 ||
        pb.size < 8 || pb.size % 4 || pg.size % 4 || inst.size < 44 || inst.size % 22 ||
        ib.size < 8 || ib.size % 4 || ig.size % 4 || sh.size < 92 || sh.size % 46)
        return false;

    memset(bank, 0, sizeof(*bank));
    unsigned presets = ph.size / 38 - 1;
    for (unsigned i = 0; i < presets; i++) {
        const uint8_t *h0 = record(ph, i, 38), *h1 = record(ph, i + 1, 38);
        unsigned prog = le16(h0 + 20), bnk = le16(h0 + 22);
        unsigned pb0 = le16(h0 + 24), pb1 = le16(h1 + 24);
        if (pb0 > pb1 || !record(pb, pb1, 4))
            return false;
        if (bnk != 0 && !(bnk == 128 && prog == 0))
            continue;
        if (bnk == 0 && prog >= 128)
            continue;

        unsigned first_zone = bank->zone_count;
        gen_state_t pglob;
        gen_zero(&pglob);
        for (unsigned bi = pb0; bi < pb1; bi++) {
            unsigned g0, g1;
            if (!bag_range(pb, pg, bi, &g0, &g1))
                return false;
            int ins_idx = -1;
            for (unsigned gi = g0; gi < g1; gi++) {
                const uint8_t *gp = record(pg, gi, 4);
                if (le16(gp) == 41)
                    ins_idx = (int)le16(gp + 2);
            }
            if (ins_idx < 0) {
                if (bi == pb0) {
                    for (unsigned gi = g0; gi < g1; gi++) {
                        const uint8_t *gp = record(pg, gi, 4);
                        apply_gen(&pglob, le16(gp), (int16_t)le16(gp + 2), false);
                    }
                }
                continue;
            }
            gen_state_t pdelta = pglob;
            for (unsigned gi = g0; gi < g1; gi++) {
                const uint8_t *gp = record(pg, gi, 4);
                apply_gen(&pdelta, le16(gp), (int16_t)le16(gp + 2), false);
            }
            if (!load_inst(bank, samples, inst, ib, ig, sh, (unsigned)ins_idx, &pdelta))
                return false;
        }
        unsigned added = bank->zone_count - first_zone;
        if (!added)
            continue;
        if (bnk == 128) {
            bank->drum_first = (uint16_t)first_zone;
            bank->drum_count = (uint16_t)added;
        } else {
            bank->program_first[prog] = (uint16_t)first_zone;
            bank->program_count[prog] = (uint16_t)added;
        }
        bank->count++;
    }
    return bank->count > 0;
}
