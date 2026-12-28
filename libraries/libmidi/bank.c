#include <midi.h>
#include <string.h>

typedef struct {
    const uint8_t *data;
    size_t size;
} span_t;

static unsigned le16(const uint8_t *p) { return p[0] | p[1] << 8; }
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

static const uint8_t *zone(span_t bags, span_t gens, unsigned index, unsigned count)
{
    const uint8_t *b = record(bags, index, 4);
    if (!b || !record(bags, index+1, 4))
        return NULL;
    unsigned first = le16(b);
    if (le16(b+4) != first+count || !record(gens, first+count, 4))
        return NULL;
    return gens.data + first*4;
}

/* Timecents in this bank are whole powers of two relative to one second. */
static int frames(const uint8_t *p)
{
    int tc = (int16_t)le16(p);
    return tc > 0 || tc < -12000 || tc%1200 ? 0 : MIDI_RATE >> (-tc/1200);
}

bool midi_bank_open(midi_bank_t *bank, const void *sf2, size_t bytes)
{
    if (!bank || !sf2)
        return false;
    bank->count = 0;
    span_t root = find((span_t){sf2, bytes}, "RIFF", "sfbk");
    span_t samples = find(find(root, "LIST", "sdta"), "smpl", NULL);
    span_t data = find(root, "LIST", "pdta");
    span_t presets = find(data, "phdr", NULL), pb = find(data, "pbag", NULL);
    span_t pg = find(data, "pgen", NULL), inst = find(data, "inst", NULL);
    span_t ib = find(data, "ibag", NULL), ig = find(data, "igen", NULL);
    span_t sh = find(data, "shdr", NULL);
    if (presets.size % 38 || presets.size < 76 || presets.size/38 > 17)
        return false;
    unsigned count = presets.size/38 - 1;
    for (unsigned i = 0; i < count; i++) {
        const uint8_t *p = record(presets, i, 38);
        const uint8_t *g = zone(pb, pg, le16(p+24), 1);
        if (!g || le16(g) != 41 || le16(p+20) > 127 || le16(p+22) ||
            le16(p+62) != le16(p+24)+1)
            return false;
        const uint8_t *ins = record(inst, le16(g+2), 22);
        if (!ins || !record(inst, le16(g+2)+1, 22) || le16(ins+42) != le16(ins+20)+1)
            return false;
        const uint8_t *z = zone(ib, ig, le16(ins+20), 6);
        if (!z || le16(z) != 34 || le16(z+4) != 36 || le16(z+8) != 37 ||
            le16(z+12) != 38 || le16(z+16) != 54 || le16(z+18) != 1 || le16(z+20) != 53)
            return false;
        const uint8_t *s = record(sh, le16(z+22), 46);
        if (!s || le32(s+36) != MIDI_RATE/2 || s[40] > 127 || s[41] || le16(s+44) != 1 ||
            le32(s+20) > le32(s+28) || le32(s+32) > le32(s+24) ||
            le32(s+24) > samples.size/2 || le32(s+32) <= le32(s+28) ||
            le32(s+32)-le32(s+20) > 32767)
            return false;
        midi_patch_t patch = {
            .wave = samples.data+2*le32(s+20), .program = le16(p+20), .root = s[40],
            .loop = le32(s+28)-le32(s+20), .end = le32(s+32)-le32(s+20),
            .attack = frames(z+2), .decay = frames(z+6), .release = frames(z+14),
            .sustain = 32767 >> (le16(z+10)/60 > 15 ? 15 : le16(z+10)/60)
        };
        if (!patch.attack || !patch.decay || !patch.release)
            return false;
        bank->patches[i] = patch;
    }
    bank->count = count;
    return true;
}
