#include <GL/gl.h>
#include <ciel/api.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* --- Lightweight zero-SoundFont chiptune SMF MIDI synthesizer (~6 KiB RAM) --- */
enum {
    CHIP_RATE = 22050,
    CHIP_MAX_TRACKS = 8,
    CHIP_VOICES = 8
};

typedef struct {
    const uint8_t *start, *pos, *end;
    uint32_t next_tick;
    uint8_t running;
    bool done;
} smf_track_t;

typedef struct {
    bool active;
    uint8_t ch, note, vel;
    uint32_t phase, inc;
    int32_t env, decay;
    uint32_t drum_age;
} chip_voice_t;

static uint8_t song_buf[8192];
static unsigned song_size;
static smf_track_t smf_tracks[CHIP_MAX_TRACKS];
static unsigned smf_ntrack;
static uint32_t smf_div = 96;
static uint32_t smf_tempo = 422535; /* 142 BPM default */
static uint32_t smf_cur_tick;
static uint64_t smf_sample_acc;
static uint32_t lfsr_state = 0xACE1u;
static chip_voice_t voices[CHIP_VOICES];
static int audio_fd = -1;
static int16_t pcm_buf[512];
static int pcm_pending;
static bool muted;

/* Precomputed 16.16 phase increments for MIDI notes 0..127 at 22050 Hz:
 * inc(n) = freq(n) * 2^32 / 22050 */
static uint32_t note_inc[128];

static void build_note_table(void)
{
    /* Exact 12-TET ratios from A4 = 440 Hz (MIDI 69) using pure integer/float math */
    static const GLfloat semitone[12] = {
        1.0000000f, 1.0594631f, 1.1224620f, 1.1892071f,
        1.2599210f, 1.3348399f, 1.4142136f, 1.4983071f,
        1.5874011f, 1.6817928f, 1.7817974f, 1.8877486f
    };
    for (int n = 0; n < 128; n++) {
        int diff = n - 69;
        int oct = diff >= 0 ? (diff / 12) : ((diff - 11) / 12);
        int semi = diff - oct * 12;
        GLfloat freq = 440.0f * semitone[semi];
        while (oct > 0) { freq *= 2.0f; oct--; }
        while (oct < 0) { freq *= 0.5f; oct++; }
        note_inc[n] = (uint32_t)(freq * (4294967296.0f / (GLfloat)CHIP_RATE));
    }
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t read_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_vlq(const uint8_t **pp, const uint8_t *end)
{
    uint32_t v = 0;
    for (int i = 0; i < 4 && *pp < end; i++) {
        uint8_t b = *(*pp)++;
        v = (v << 7) | (b & 0x7Fu);
        if (!(b & 0x80u))
            break;
    }
    return v;
}

static void smf_reset(void)
{
    memset(voices, 0, sizeof(voices));
    smf_cur_tick = 0;
    smf_sample_acc = 0;
    for (unsigned i = 0; i < smf_ntrack; i++) {
        smf_tracks[i].pos = smf_tracks[i].start;
        smf_tracks[i].running = 0;
        smf_tracks[i].done = (smf_tracks[i].pos >= smf_tracks[i].end);
        smf_tracks[i].next_tick = smf_tracks[i].done
                                      ? 0xFFFFFFFFu
                                      : read_vlq(&smf_tracks[i].pos, smf_tracks[i].end);
    }
}

static bool smf_parse(const uint8_t *data, unsigned len)
{
    if (len < 14 || memcmp(data, "MThd", 4) != 0)
        return false;
    uint32_t hlen = read_be32(data + 4);
    if (hlen < 6 || 8 + hlen > len)
        return false;
    uint16_t ntrks = read_be16(data + 10);
    uint16_t div = read_be16(data + 12);
    if (!div || (div & 0x8000u))
        return false;
    smf_div = div;
    smf_ntrack = 0;
    const uint8_t *p = data + 8 + hlen;
    const uint8_t *end = data + len;
    while (p + 8 <= end && smf_ntrack < ntrks && smf_ntrack < CHIP_MAX_TRACKS) {
        uint32_t clen = read_be32(p + 4);
        p += 8;
        if (p + clen > end)
            break;
        if (memcmp(p - 8, "MTrk", 4) == 0) {
            smf_tracks[smf_ntrack].start = p;
            smf_tracks[smf_ntrack].end = p + clen;
            smf_ntrack++;
        }
        p += clen;
    }
    if (!smf_ntrack)
        return false;
    smf_reset();
    return true;
}

static void voice_note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    if (note >= 128)
        return;
    /* Reuse same channel/note or grab free/quietest slot */
    int slot = -1;
    int32_t min_env = 0x7FFFFFFF;
    for (int i = 0; i < CHIP_VOICES; i++) {
        if (!voices[i].active) { slot = i; break; }
        if (voices[i].ch == ch && (ch != 9 || voices[i].note == note)) {
            slot = i;
            break;
        }
        if (voices[i].env < min_env) {
            min_env = voices[i].env;
            slot = i;
        }
    }
    if (slot < 0) slot = 0;
    chip_voice_t *v = &voices[slot];
    v->active = true;
    v->ch = ch;
    v->note = note;
    v->vel = vel;
    v->phase = 0;
    v->inc = note_inc[note];
    v->env = (int32_t)vel * 256;
    v->drum_age = 0;
    if (ch == 9) {
        /* Kick = fast pitch sweep; Snare = medium noise; Hi-hat = short crisp tick */
        v->decay = (note == 36) ? 14 : (note == 38 ? 16 : 42);
    } else if (ch == 0) {
        v->decay = 2; /* bright sustained lead */
    } else if (ch == 1) {
        v->decay = 3; /* punchy bass */
    } else {
        v->decay = 5; /* crisp arpeggio */
    }
}

static void voice_note_off(uint8_t ch, uint8_t note)
{
    if (ch == 9)
        return;
    for (int i = 0; i < CHIP_VOICES; i++) {
        if (voices[i].active && voices[i].ch == ch && voices[i].note == note)
            voices[i].decay = 28; /* snappy release without click */
    }
}

static void smf_step_tick(void)
{
    bool any_alive = false;
    for (unsigned t = 0; t < smf_ntrack; t++) {
        smf_track_t *tr = &smf_tracks[t];
        while (!tr->done && tr->next_tick <= smf_cur_tick) {
            if (tr->pos >= tr->end) { tr->done = true; break; }
            uint8_t st = *tr->pos;
            if (st & 0x80u) {
                tr->pos++;
                if (st < 0xF0u)
                    tr->running = st;
            } else {
                st = tr->running;
            }
            if (st == 0xFFu) {
                if (tr->pos >= tr->end) { tr->done = true; break; }
                uint8_t type = *tr->pos++;
                uint32_t mlen = read_vlq(&tr->pos, tr->end);
                if (type == 0x51u && mlen == 3 && tr->pos + 3 <= tr->end) {
                    smf_tempo = ((uint32_t)tr->pos[0] << 16) |
                                ((uint32_t)tr->pos[1] << 8) | tr->pos[2];
                } else if (type == 0x2Fu) {
                    tr->done = true;
                }
                tr->pos += (tr->pos + mlen <= tr->end) ? mlen : (uint32_t)(tr->end - tr->pos);
            } else if (st == 0xF0u || st == 0xF7u) {
                uint32_t slen = read_vlq(&tr->pos, tr->end);
                tr->pos += (tr->pos + slen <= tr->end) ? slen : (uint32_t)(tr->end - tr->pos);
            } else {
                uint8_t kind = st & 0xF0u;
                uint8_t ch = st & 0x0Fu;
                if (kind == 0xC0u || kind == 0xD0u) {
                    if (tr->pos < tr->end) tr->pos++;
                } else if (tr->pos + 2 <= tr->end) {
                    uint8_t d1 = tr->pos[0], d2 = tr->pos[1];
                    tr->pos += 2;
                    if (kind == 0x90u && d2 > 0)
                        voice_note_on(ch, d1, d2);
                    else if (kind == 0x80u || (kind == 0x90u && d2 == 0))
                        voice_note_off(ch, d1);
                } else {
                    tr->done = true;
                }
            }
            if (!tr->done && tr->pos < tr->end)
                tr->next_tick = smf_cur_tick + read_vlq(&tr->pos, tr->end);
            else
                tr->done = true;
        }
        if (!tr->done)
            any_alive = true;
    }
    if (!any_alive)
        smf_reset();
    else
        smf_cur_tick++;
}

static void chip_render(int16_t *out, unsigned frames)
{
    /* Samples per MIDI tick in 16.16 fixed point:
     * spt = (tempo_us / 1e6) * CHIP_RATE / smf_div */
    uint64_t spt_fp = ((uint64_t)smf_tempo * CHIP_RATE * 65536ull) /
                      ((uint64_t)smf_div * 1000000ull);
    if (spt_fp < 65536ull) spt_fp = 65536ull;

    for (unsigned f = 0; f < frames; f++) {
        while (smf_sample_acc < 65536ull) {
            smf_step_tick();
            smf_sample_acc += spt_fp;
        }
        smf_sample_acc -= 65536ull;

        int32_t mixL = 0, mixR = 0;
        for (int i = 0; i < CHIP_VOICES; i++) {
            chip_voice_t *v = &voices[i];
            if (!v->active)
                continue;
            int32_t s = 0;
            if (v->ch == 9) {
                /* Synthesized crisp 8-bit drums */
                lfsr_state = (lfsr_state >> 1) ^ (-(lfsr_state & 1u) & 0xB400u);
                int32_t noise = (lfsr_state & 1u) ? 1 : -1;
                if (v->note == 36) {
                    /* Punchy pitch-swept kick */
                    uint32_t kinc = (v->drum_age < 900)
                                        ? (uint32_t)(38000000u - v->drum_age * 36000u)
                                        : 5600000u;
                    v->phase += kinc;
                    uint32_t p = v->phase >> 24;
                    s = (p < 128u) ? ((int32_t)p - 64) : (191 - (int32_t)p);
                    s = (s * (v->env >> 8)) / 42;
                } else if (v->note == 38) {
                    /* Snappy 8-bit snare (noise + body) */
                    v->phase += 36000000u;
                    int32_t body = (v->phase & 0x80000000u) ? 1 : -1;
                    s = ((noise * 3 + body) * (v->env >> 8)) / 6;
                } else {
                    /* Crisp closed hi-hat */
                    s = (noise * (v->env >> 8)) / 4;
                }
                v->drum_age++;
                mixL += s * 10;
                mixR += s * 10;
            } else if (v->ch == 0) {
                /* Bright 25% duty NES pulse lead */
                v->phase += v->inc;
                s = (v->phase < 0x40000000u) ? 1 : -1;
                int32_t a = (v->env >> 8) * 15;
                mixL += s * a;
                mixR += s * (a * 11 / 12);
            } else if (v->ch == 1) {
                /* Warm punchy NES triangle octave bass */
                v->phase += v->inc;
                uint32_t p = v->phase >> 25; /* 0..127 */
                int32_t tri = (p < 64u) ? ((int32_t)p - 32) : (95 - (int32_t)p);
                int32_t a = (tri * (v->env >> 8)) / 2;
                mixL += a;
                mixR += a;
            } else {
                /* Sparkly 12.5% pulse chiptune arpeggio */
                v->phase += v->inc;
                s = (v->phase < 0x20000000u) ? 1 : -1;
                int32_t a = (v->env >> 8) * 7;
                mixL += s * (a * 9 / 10);
                mixR += s * (a * 11 / 10);
            }
            v->env -= v->decay;
            if (v->env <= 0)
                v->active = false;
        }
        if (mixL > 26000) mixL = 26000;
        if (mixL < -26000) mixL = -26000;
        if (mixR > 26000) mixR = 26000;
        if (mixR < -26000) mixR = -26000;
        out[f * 2]     = (int16_t)mixL;
        out[f * 2 + 1] = (int16_t)mixR;
    }
}

static void music_stop(void)
{
    if (audio_fd >= 0) {
        ciel_audio_control(audio_fd, CIEL_AUDIO_CLOSE);
        audio_fd = -1;
    }
    pcm_pending = 0;
}

static void music_start(void)
{
    if (muted || audio_fd >= 0 || !smf_ntrack ||
        ciel_audio_control(0, CIEL_AUDIO_AVAILABLE) <= 0)
        return;
    audio_fd = ciel_audio_open(CHIP_RATE);
}

static void music_init(void)
{
    build_note_table();
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_APP_BUNDLE, "assets/theme.mid", path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    unsigned used = 0;
    while (used < sizeof(song_buf)) {
        int n = ciel_read(fd, song_buf + used, sizeof(song_buf) - used);
        if (n <= 0) break;
        used += (unsigned)n;
    }
    ciel_close(fd);
    song_size = used;
    if (smf_parse(song_buf, song_size))
        music_start();
}

static void music_tick(void)
{
    if (audio_fd < 0 || muted)
        return;
    int queued = ciel_audio_control(audio_fd, CIEL_AUDIO_QUEUED);
    while (queued >= 0 && queued < 4096) {
        if (!pcm_pending) {
            chip_render(pcm_buf, 256);
            pcm_pending = 256;
        }
        int sent = ciel_pcm_write(audio_fd, pcm_buf + 2 * (256 - pcm_pending), pcm_pending);
        if (sent <= 0)
            break;
        pcm_pending -= sent;
        queued += sent;
    }
}

/* --- Authentic Layered Pixel-Art Nyan Cat (Pop-Tart + Head + Tail + 4 Paws) --- */
static uint32_t pal_color(char ch)
{
    switch (ch) {
    case 'K': return 0xFF000000u; /* Crisp black outline */
    case 'T': return 0xFFFFCC99u; /* Toasted golden Pop-Tart crust */
    case 'P': return 0xFFFF99FFu; /* Bubblegum pink frosting */
    case 'S': return 0xFFFF3399u; /* Hot-pink sprinkles */
    case 'G': return 0xFF999999u; /* Classic grey fur */
    case 'W': return 0xFFFFFFFFu; /* Glossy eye sparkle */
    case 'R': return 0xFFFF9999u; /* Cute rosy cheeks */
    default:  return 0x00000000u;
    }
}

/* 22x18 Rounded Pop-Tart body */
static const char *const poptart_art[18] = {
    "..KKKKKKKKKKKKKKKKKK..",
    ".KTTTTTTTTTTTTTTTTTTK.",
    "KTTTPPPPPPPPPPPPPPTTTK",
    "KTTPPPPPSPPPPPPPSPPTTK",
    "KTTPPPPPPPPPPPPPPPPTTK",
    "KTTPPPSPPPPPPPSPPPPTTK",
    "KTTPPPPPPPPPPPPPPPPTTK",
    "KTTPPPPPPPSPPPPPPPPTTK",
    "KTTPPPSPPPPPPPPPSPPTTK",
    "KTTPPPPPPPPPSPPPPPPTTK",
    "KTTPPPPPPPPPPPPPPPPTTK",
    "KTTPPSPPPPPPPPPSPPPTTK",
    "KTTPPPPPPPSPPPPPPPPTTK",
    "KTTPPPPPPPPPPPSPPPPTTK",
    "KTTPPPSPPPPPPPPPPPPTTK",
    "KTTTPPPPPPPPPPPPPPTTTK",
    ".KTTTTTTTTTTTTTTTTTTK.",
    "..KKKKKKKKKKKKKKKKKK.."
};

/* 16x12 Iconic Nyan Cat head (separate top layer: bobs cleanly with zero seams!) */
static const char *const head_art[12] = {
    "..KK........KK..",
    ".KGGK......KGGK.",
    ".KGGGK....KGGGK.",
    "KGGGGGK..KGGGGGK",
    "KGGGGGGKKGGGGGGK",
    "KGGGGGGGGGGGGGGK",
    "KGGGWKGGGGWKGGGK",
    "KGGGKKGGKGKKGGGK",
    "KGRRGGKGKGKGRRGK",
    "KGRRGGKKKKKGRRGK",
    ".KGGGGGGGGGGGGK.",
    "..KKKKKKKKKKKK.."
};

/* 7x6 Animated waving tail (6 frames) */
static const char *const tail_art[6][6] = {
    { ".KK....", "KGGK...", ".KGGK..", "..KGGKK", "...KKKK", "......." },
    { ".......", ".KK....", "KGGKK..", ".KGGGKK", "..KKKKK", "......." },
    { ".......", ".......", "KKKKKK.", "KGGGGG.", ".KKKKKK", "......." },
    { ".......", ".......", "...KKKK", "..KGGKK", ".KGGK..", "KGGK..." },
    { ".......", ".......", "....KKK", "..KKGGK", ".KGGGK.", "..KKKK." },
    { ".......", "..KK...", ".KGGKK.", "..KGGKK", "...KKKK", "......." },
};

/* 4x3 Cute paw */
static const char *const paw_art[3] = {
    "KGGK",
    "KGGK",
    ".KK."
};

static void draw_ascii_layer(int ox, int oy, int sc, const char *const *rows, int w, int h)
{
    for (int y = 0; y < h; y++) {
        const char *row = rows[y];
        for (int x = 0; x < w; x++) {
            uint32_t c = pal_color(row[x]);
            if (c)
                glDrawRect(ox + x * sc, oy + y * sc, sc, sc, c);
        }
    }
}

/* Iconic 6-phase Nyan Cat sparkling white pixel stars */
static void draw_nyan_star(int cx, int cy, int phase, int s)
{
    const uint32_t w = 0xFFFFFFFFu;
    switch (phase % 6) {
    case 0:
        glDrawRect(cx, cy, s, s, w);
        break;
    case 1:
        glDrawRect(cx - s, cy, s, s, w);
        glDrawRect(cx + s, cy, s, s, w);
        glDrawRect(cx, cy - s, s, s, w);
        glDrawRect(cx, cy + s, s, s, w);
        break;
    case 2:
        glDrawRect(cx - 2 * s, cy, s, s, w);
        glDrawRect(cx + 2 * s, cy, s, s, w);
        glDrawRect(cx, cy - 2 * s, s, s, w);
        glDrawRect(cx, cy + 2 * s, s, s, w);
        glDrawRect(cx - s, cy, s, s, w);
        glDrawRect(cx + s, cy, s, s, w);
        glDrawRect(cx, cy - s, s, s, w);
        glDrawRect(cx, cy + s, s, s, w);
        break;
    case 3:
        glDrawRect(cx - 3 * s, cy, s, s, w);
        glDrawRect(cx + 3 * s, cy, s, s, w);
        glDrawRect(cx, cy - 3 * s, s, s, w);
        glDrawRect(cx, cy + 3 * s, s, s, w);
        glDrawRect(cx - 2 * s, cy, s, s, w);
        glDrawRect(cx + 2 * s, cy, s, s, w);
        glDrawRect(cx, cy - 2 * s, s, s, w);
        glDrawRect(cx, cy + 2 * s, s, s, w);
        glDrawRect(cx, cy, s, s, w);
        break;
    case 4:
        glDrawRect(cx - 3 * s, cy, s, s, w);
        glDrawRect(cx + 3 * s, cy, s, s, w);
        glDrawRect(cx, cy - 3 * s, s, s, w);
        glDrawRect(cx, cy + 3 * s, s, s, w);
        glDrawRect(cx - 2 * s, cy - 2 * s, s, s, w);
        glDrawRect(cx + 2 * s, cy - 2 * s, s, s, w);
        glDrawRect(cx - 2 * s, cy + 2 * s, s, s, w);
        glDrawRect(cx + 2 * s, cy + 2 * s, s, s, w);
        break;
    default:
        glDrawRect(cx - 3 * s, cy, s, s, w);
        glDrawRect(cx + 3 * s, cy, s, s, w);
        glDrawRect(cx, cy - 3 * s, s, s, w);
        glDrawRect(cx, cy + 3 * s, s, s, w);
        break;
    }
}

static const uint32_t rainbow[6] = {
    0xFFFF0000u, /* Red */
    0xFFFF9900u, /* Orange */
    0xFFFFFF00u, /* Yellow */
    0xFF33FF00u, /* Green */
    0xFF0099FFu, /* Blue */
    0xFF6633FFu, /* Purple */
};

typedef struct {
    int x, y, phase;
} star_t;

int main(void)
{
    unsigned w = 480, h = 300;
    if (glIsLowMemory()) {
        w = 360;
        h = 225;
    }
    int win = ciel_gui_open("Nyancat", w, h);
    if (win < 0)
        return 1;
    ciel_gui_size_t sz = {w, h};
    ciel_gui_surface_size(win, &sz);
    if (sz.width && sz.height) {
        w = sz.width;
        h = sz.height;
    }

    /* Fixed crisp pixel-art internal buffer (240x150 = 144 KiB, O(1) RAM at ANY window size!) */
    unsigned rw = 240, rh = 150;
    if (rw > w || rh > h)
        glFitResolution(w, h, 240u, 150u, &rw, &rh);
    gl_context_t *ctx = glCreateContext(rw, rh, 0);
    if (!ctx) {
        ciel_gui_close(win);
        return 1;
    }

    music_init();
    ciel_gui_timer(win, 16);

    /* Balanced starfield across the 240x150 pixel-art cosmos */
    star_t stars[18];
    unsigned seed = 0x51A27u;
    for (int i = 0; i < 18; i++) {
        seed = seed * 1664525u + 1013904223u;
        stars[i].x = (int)(seed % rw);
        stars[i].y = 10 + (i * ((int)rh - 24)) / 18;
        stars[i].phase = i % 6;
    }

    GLfloat anim_t = 0.0f;
    bool paused = false;
    bool mode3d = false;
    uint32_t last_tick = glGetTicksMs();
    uint32_t start_tick = last_tick;

    bool running = true;
    while (running) {
        ciel_gui_event_t ev;
        if (ciel_gui_event(win, &ev) <= 0)
            break;
        if (ev.type == CIEL_GUI_CLOSE) {
            running = false;
        } else if (ev.type == CIEL_GUI_RESIZE) {
            ciel_gui_size_t nsz = {0, 0};
            if (!ciel_gui_surface_size(win, &nsz) && nsz.width >= 120 && nsz.height >= 90) {
                w = nsz.width;
                h = nsz.height;
                unsigned nrw = 240, nrh = 150;
                glFitResolution(w, h, 240u, 150u, &nrw, &nrh);
                if (nrw != rw || nrh != rh) {
                    rw = nrw;
                    rh = nrh;
                    glResizeContext(ctx, rw, rh);
                }
            }
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.code == CIEL_KEY_ESCAPE || ev.ch == 'q' || ev.ch == 'Q')
                running = false;
            else if (ev.ch == ' ')
                paused = !paused;
            else if (ev.ch == 'm' || ev.ch == 'M') {
                muted = !muted;
                if (muted) music_stop(); else music_start();
            } else if (ev.ch == '3') {
                mode3d = !mode3d;
            }
        } else if (ev.type == CIEL_GUI_TIMER) {
            music_tick();
            uint32_t now = glGetTicksMs();
            GLfloat dt = (GLfloat)(now - last_tick) * 0.001f;
            if (dt > 0.1f) dt = 0.1f;
            last_tick = now;
            if (!paused) {
                anim_t += dt;
                for (int i = 0; i < 18; i++) {
                    stars[i].x -= 3;
                    if (stars[i].x < -8) {
                        stars[i].x = (int)rw + 8;
                        stars[i].y = 8 + ((stars[i].y * 53 + 29) % ((int)rh - 18));
                    }
                }
            }

            /* Authentic Nyan Cat #003366 deep space blue */
            glClearColor(0.0f, 0.20f, 0.40f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);

            int sc = (rw >= 200 && rh >= 130) ? 3 : 2;
            int frame = ((int)(anim_t * 14.0f)) % 6;

            /* Iconic 6-frame bounce offsets */
            static const int body_dy_tbl[6] = { 0, 0, 1, 1, 0, 0 };
            static const int head_dx_tbl[6] = { 0, 1, 1, 1, 0, 0 };
            static const int head_dy_tbl[6] = { 0, 0, 1, 1, 1, 0 };
            static const int paw_dx_tbl[6]  = { -1, 0, 1, 1, 0, -1 };

            int base_x = (int)rw / 2 - 14 * sc;
            int base_y = (int)rh / 2 - 10 * sc;
            int body_y = base_y + body_dy_tbl[frame] * sc;
            int star_sz = (sc >= 3) ? 2 : 1;

            if (mode3d) {
                /* 3D perspective waving GL rainbow ribbon (drawn on GPU before CPU sprites -> zero upload!) */
                glDisable(GL_DEPTH_TEST);
                glDisable(GL_CULL_FACE);
                glDisable(GL_LIGHTING);
                glDisable(GL_BLEND);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                glPerspective(52.0f, (GLfloat)rw / (GLfloat)rh, 0.1f, 30.0f);
                glMatrixMode(GL_MODELVIEW);
                glLoadIdentity();
                glTranslatef(0.0f, 0.0f, -3.2f);
                glRotatef(gl_fast_sin(anim_t * 1.4f) * 14.0f, 1.0f, 0.0f, 0.0f);
                glRotatef(-16.0f + gl_fast_cos(anim_t * 0.9f) * 8.0f, 0.0f, 1.0f, 0.0f);
                for (int s = 0; s < 6; s++) {
                    uint32_t rc = rainbow[s];
                    GLfloat r = ((rc >> 16) & 255u) / 255.0f;
                    GLfloat g = ((rc >> 8)  & 255u) / 255.0f;
                    GLfloat b = (rc & 255u) / 255.0f;
                    GLfloat ytop = 0.60f - (GLfloat)s * 0.20f;
                    GLfloat ybot = ytop - 0.20f;
                    glBegin(GL_TRIANGLE_STRIP);
                    glColor3f(r, g, b);
                    for (int k = 0; k <= 12; k++) {
                        GLfloat x3 = -3.4f + (GLfloat)k * 0.30f;
                        GLfloat wv = gl_fast_sin(anim_t * 8.0f - (GLfloat)k * 0.7f) * 0.16f;
                        GLfloat z3 = gl_fast_cos(anim_t * 4.0f - (GLfloat)k * 0.5f) * 0.18f;
                        glVertex3f(x3, ytop + wv, z3);
                        glVertex3f(x3, ybot + wv, z3);
                    }
                    glEnd();
                }
                /* Sparkling scrolling pixel stars */
                for (int i = 0; i < 18; i++) {
                    int ph = (stars[i].phase + (int)(anim_t * 11.0f)) % 6;
                    draw_nyan_star(stars[i].x, stars[i].y, ph, star_sz);
                }
            } else {
                /* Sparkling scrolling pixel stars */
                for (int i = 0; i < 18; i++) {
                    int ph = (stars[i].phase + (int)(anim_t * 11.0f)) % 6;
                    draw_nyan_star(stars[i].x, stars[i].y, ph, star_sz);
                }
                /* Authentic stepped 6-stripe Nyan Cat rainbow trail */
                int seg_w = sc * 9;
                int band_h = sc * 3; /* 6 * 3 = 18px = exact Pop-Tart height! */
                int trail_y = base_y;
                int scroll_px = ((int)(anim_t * 105.0f)) % (seg_w * 2);
                int end_x = base_x + 10 * sc;
                for (int sx = -seg_w * 2; sx < end_x + seg_w * 2; sx += seg_w) {
                    int rx = sx - scroll_px;
                    if (rx >= end_x)
                        continue;
                    int seg_idx = ((sx / seg_w) + 100) & 1;
                    int dy = seg_idx ? -sc : sc;
                    int seg_draw_w = (rx + seg_w > end_x) ? (end_x - rx) : seg_w;
                    if (seg_draw_w <= 0)
                        continue;
                    for (int b = 0; b < 6; b++)
                        glDrawRect(rx, trail_y + b * band_h + dy, seg_draw_w, band_h, rainbow[b]);
                }
            }

            /* 1. Animated waving tail */
            draw_ascii_layer(base_x, body_y + 9 * sc, sc, tail_art[frame], 7, 6);

            /* 2. Four cute bouncing paws */
            int pdx = paw_dx_tbl[frame] * sc;
            int paw_y = body_y + 17 * sc;
            draw_ascii_layer(base_x + 6 * sc + pdx,  paw_y, sc, paw_art, 4, 3);
            draw_ascii_layer(base_x + 11 * sc + pdx, paw_y, sc, paw_art, 4, 3);
            draw_ascii_layer(base_x + 18 * sc + pdx, paw_y, sc, paw_art, 4, 3);
            draw_ascii_layer(base_x + 23 * sc + pdx, paw_y, sc, paw_art, 4, 3);

            /* 3. Rounded toasted Pop-Tart with pink frosting & sprinkles */
            draw_ascii_layer(base_x + 5 * sc, body_y, sc, poptart_art, 22, 18);

            /* 4. Iconic adorable cat head drawn cleanly on top */
            int hx = base_x + (18 + head_dx_tbl[frame]) * sc;
            int hy = base_y + (5 + head_dy_tbl[frame]) * sc;
            draw_ascii_layer(hx, hy, sc, head_art, 16, 12);

            /* Minimal clean HUD (no big boxy overlay) */
            unsigned secs = (now - start_tick) / 1000u;
            char hud[80];
            if (mode3d) {
                snprintf(hud, sizeof(hud), "%u:%02u [3D:%s]%s",
                         secs / 60u, secs % 60u, glGetRendererString(ctx),
                         muted ? " [MUTE]" : "");
            } else {
                snprintf(hud, sizeof(hud), "%u:%02u%s",
                         secs / 60u, secs % 60u, muted ? " [MUTE]" : "");
            }
            glDrawText(4, 3, hud, 0xFFFFFFFFu, 0x00000000u);
            glDrawText(4, (int)rh - 10, "[3]3D [M]Mute [Space]Pause",
                       0xFFB8DCFFu, 0x00000000u);

            glSwapBuffersScaled(win, w, h);
        }
    }

    music_stop();
    glDestroyContext(ctx);
    ciel_gui_close(win);
    return 0;
}
