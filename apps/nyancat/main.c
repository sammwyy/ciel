#include <GL/gl.h>
#include <ciel/api.h>
#include <midi.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* --- MIDI soundtrack player using sky.sf2 via libmidi.so.1 --- */
static midi_bank_t bank;
static uint8_t *bank_data;
static midi_player_t player;
static uint8_t song[8192];
static unsigned song_size;
static int audio_fd = -1;
static int16_t pcm[512];
static int pcm_pending;
static bool muted;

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
    if (muted || audio_fd >= 0 || !song_size ||
        ciel_audio_control(0, CIEL_AUDIO_AVAILABLE) <= 0)
        return;
    if (!bank.count) {
        int fd = ciel_open("/system/sounds/sky.sf2");
        uint64_t sz = 0;
        if (fd < 0 || ciel_file_size(fd, &sz) || !sz || sz > 4u * 1024u * 1024u) {
            if (fd >= 0) ciel_close(fd);
            return;
        }
        uint8_t *buf = malloc((size_t)sz);
        if (!buf) {
            ciel_close(fd);
            return;
        }
        unsigned used = 0;
        while (used < (unsigned)sz) {
            int n = ciel_read(fd, buf + used, (unsigned)sz - used);
            if (n <= 0) break;
            used += (unsigned)n;
        }
        ciel_close(fd);
        if (used != (unsigned)sz || !midi_bank_open(&bank, buf, used)) {
            free(buf);
            return;
        }
        bank_data = buf;
    }
    audio_fd = ciel_audio_open(MIDI_RATE);
    if (audio_fd < 0)
        return;
    if (!player.bank && !midi_open(&player, &bank, song, song_size, true)) {
        song_size = 0;
        music_stop();
    }
}

static void music_init(void)
{
    char path[CIEL_PATH_MAX];
    if (ciel_path(CIEL_APP_BUNDLE, "assets/theme.mid", path, sizeof(path)))
        return;
    int fd = ciel_open(path);
    if (fd < 0)
        return;
    unsigned used = 0;
    while (used < sizeof(song)) {
        int n = ciel_read(fd, song + used, sizeof(song) - used);
        if (n <= 0) break;
        used += (unsigned)n;
    }
    ciel_close(fd);
    song_size = used;
    music_start();
}

static void music_tick(void)
{
    if (audio_fd < 0 || muted)
        return;
    int queued = ciel_audio_control(audio_fd, CIEL_AUDIO_QUEUED);
    while (queued >= 0 && queued < 4096) {
        if (!pcm_pending) {
            midi_render(&player, pcm, 256, 78, 0);
            pcm_pending = 256;
        }
        int sent = ciel_pcm_write(audio_fd, pcm + 2 * (256 - pcm_pending), pcm_pending);
        if (sent <= 0)
            break;
        pcm_pending -= sent;
        queued += sent;
    }
}

/* --- Authentic pixel-art Nyancat sprite (26x18) rendered via libgl --- */
/* Legend:
 * '.' transparent  'K' black outline  'T' tan biscuit  'P' pink frosting
 * 'S' hot-pink sprinkle  'G' grey cat  'W' white eye shine  'R' rosy cheek
 */
static const char *const cat_body[18] = {
    "....KKKKKKKKKKKKKK........",
    "...KTTTTTTTTTTTTTTK.......",
    "..KTTPPPPPPPPPPPPTTK......",
    "..KTPPPPSPPPPPPPSPTK......",
    "..KTPPPPPPPPSPPPPPTK.KK.KK",
    "..KTPSPPPPPPPPPPPPTKKGGKGG",
    "..KTPPPPPPSPPPPPPPTKGGGGGK",
    "KKKTPPPPPPPPPPPSPPTKGGGGGK",
    "KGKTPPPPSPPPPPPPPPTKGKWKGK",
    ".KKTPPPPPPPPSPPPPPTKGGKGGK",
    "..KTPSPPPPPPPPPPPPTKRGKGRK",
    "..KTTPPPPPPPPPPPPTTKGGGGGK",
    "...KTTTTTTTTTTTTTTK.KKKKKK",
    "....KKKKKKKKKKKKKK........",
    "....KGGK..KGGK..KGGK......",
    "....KKKK..KKKK..KKKK......",
    "..........................",
    ".........................."
};

static uint32_t palette_char(char ch)
{
    switch (ch) {
    case 'K': return 0xFF141418u;
    case 'T': return 0xFFF5C987u;
    case 'P': return 0xFFFF98D6u;
    case 'S': return 0xFFFF2F8Fu;
    case 'G': return 0xFF9EA2ACu;
    case 'W': return 0xFFFFFFFFu;
    case 'R': return 0xFFFF7AA8u;
    default:  return 0x00000000u;
    }
}

static void build_cat_frame(uint32_t out[26 * 18], int frame)
{
    memset(out, 0, 26 * 18 * sizeof(uint32_t));
    int head_dx = (frame == 1 || frame == 2) ? 1 : 0;
    int head_dy = (frame == 2 || frame == 3) ? 1 : 0;
    int leg_shift = (frame % 3) - 1;
    int tail_dy = (frame == 0 || frame == 5) ? -1 : (frame == 2 || frame == 3) ? 1 : 0;

    for (int y = 0; y < 18; y++) {
        for (int x = 0; x < 26; x++) {
            char ch = cat_body[y][x];
            if (ch == '.')
                continue;
            int dx = x, dy = y;
            if (x >= 19 && y >= 4 && y <= 13) {
                dx += head_dx;
                dy += head_dy;
            } else if (x < 3 && y >= 7 && y <= 10) {
                dy += tail_dy;
            } else if (y >= 14) {
                dx += leg_shift;
            }
            if (dx >= 0 && dx < 26 && dy >= 0 && dy < 18)
                out[dy * 26 + dx] = palette_char(ch);
        }
    }
}

/* Twinkling 4-point pixel star (6 animation phases) */
static void draw_star(int cx, int cy, int phase, int s)
{
    uint32_t w = 0xFFFFFFFFu;
    uint32_t g = 0xFFAAD8FFu;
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
        glDrawRect(cx - s, cy, s, s, g);
        glDrawRect(cx + s, cy, s, s, g);
        glDrawRect(cx, cy - s, s, s, g);
        glDrawRect(cx, cy + s, s, s, g);
        break;
    case 3:
        glDrawRect(cx - 3 * s, cy, s, s, w);
        glDrawRect(cx + 3 * s, cy, s, s, w);
        glDrawRect(cx, cy - 3 * s, s, s, w);
        glDrawRect(cx, cy + 3 * s, s, s, w);
        glDrawRect(cx, cy, s, s, w);
        break;
    case 4:
        glDrawRect(cx - 2 * s, cy - 2 * s, s, s, g);
        glDrawRect(cx + 2 * s, cy - 2 * s, s, s, g);
        glDrawRect(cx - 2 * s, cy + 2 * s, s, s, g);
        glDrawRect(cx + 2 * s, cy + 2 * s, s, s, g);
        glDrawRect(cx, cy, s, s, w);
        break;
    default:
        glDrawRect(cx - s, cy - s, s, s, g);
        glDrawRect(cx + s, cy + s, s, s, g);
        break;
    }
}

static const uint32_t rainbow[6] = {
    0xFFFF1E1Eu, /* Red */
    0xFFFF9800u, /* Orange */
    0xFFFFF000u, /* Yellow */
    0xFF36E22Eu, /* Green */
    0xFF1496FFu, /* Blue */
    0xFF7A38FFu, /* Purple */
};

typedef struct {
    int x, y, phase;
} star_t;

int main(void)
{
    unsigned w = 480, h = 320;
    if (glIsLowMemory()) {
        w = 360;
        h = 240;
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
    gl_context_t *ctx = glCreateContext(w, h, GL_CTX_DEPTH);
    if (!ctx) {
        ciel_gui_close(win);
        return 1;
    }

    music_init();
    ciel_gui_timer(win, 25);

    uint32_t cat_frames[6][26 * 18];
    for (int f = 0; f < 6; f++)
        build_cat_frame(cat_frames[f], f);

    star_t stars[24];
    unsigned seed = 0x51A27u;
    for (int i = 0; i < 24; i++) {
        seed = seed * 1664525u + 1013904223u;
        stars[i].x = (int)(seed % (w ? w : 360));
        seed = seed * 1664525u + 1013904223u;
        stars[i].y = (int)(seed % (h ? h : 240));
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
            if (!ciel_gui_surface_size(win, &nsz) && nsz.width >= 160 && nsz.height >= 120) {
                w = nsz.width;
                h = nsz.height;
                glResizeContext(ctx, w, h);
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
                for (int i = 0; i < 24; i++) {
                    stars[i].x -= 3;
                    if (stars[i].x < -12) {
                        stars[i].x = (int)w + 12;
                        stars[i].y = (stars[i].y * 73 + 41) % (int)h;
                    }
                }
            }

            /* Classic Nyancat deep cosmos blue */
            glClearColor(0.055f, 0.255f, 0.505f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

            int scale = (w >= 420) ? 5 : 4;
            int frame = ((int)(anim_t * 11.0f)) % 6;

            /* Scrolling twinkling stars */
            for (int i = 0; i < 24; i++) {
                int ph = (stars[i].phase + (int)(anim_t * 8.0f)) % 6;
                draw_star(stars[i].x, stars[i].y, ph, scale > 4 ? 3 : 2);
            }

            int cat_x = (int)w / 2 - (10 * scale);
            int cat_y = (int)h / 2 - (9 * scale) + (int)(gl_fast_sin(anim_t * 11.0f) * (GLfloat)scale);

            if (mode3d) {
                /* 3D perspective GL rainbow ribbon behind Nyancat! */
                glEnable(GL_DEPTH_TEST);
                glDisable(GL_CULL_FACE);
                glMatrixMode(GL_PROJECTION);
                glLoadIdentity();
                glPerspective(55.0f, (GLfloat)w / (GLfloat)h, 0.1f, 30.0f);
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
                    for (int k = 0; k <= 14; k++) {
                        GLfloat x3 = -3.4f + (GLfloat)k * 0.26f;
                        GLfloat wv = gl_fast_sin(anim_t * 8.0f - (GLfloat)k * 0.7f) * 0.16f;
                        GLfloat z3 = gl_fast_cos(anim_t * 4.0f - (GLfloat)k * 0.5f) * 0.18f;
                        glVertex3f(x3, ytop + wv, z3);
                        glVertex3f(x3, ybot + wv, z3);
                    }
                    glEnd();
                }
            } else {
                /* Classic stepped 6-stripe rainbow wave trail */
                int seg_w = scale * 4;
                int band_h = scale * 2;
                int trail_y = (int)h / 2 - (band_h * 3);
                int scroll_px = ((int)(anim_t * 140.0f)) % (seg_w * 2);
                int end_x = cat_x + 4 * scale;
                for (int sx = -seg_w * 2; sx < end_x; sx += seg_w) {
                    int rx = sx - scroll_px;
                    int seg_idx = ((sx / seg_w) + 100) & 1;
                    int dy = seg_idx ? -scale : scale;
                    int rw = (rx + seg_w > end_x) ? (end_x - rx) : seg_w;
                    if (rw <= 0)
                        continue;
                    for (int b = 0; b < 6; b++)
                        glDrawRect(rx, trail_y + b * band_h + dy, rw, band_h, rainbow[b]);
                }
            }

            /* Animated pixel-art Nyancat */
            glDrawSprite(cat_x, cat_y, scale, cat_frames[frame], 26, 18);

            /* Clean HUD */
            unsigned secs = (now - start_tick) / 1000u;
            char hud[96];
            snprintf(hud, sizeof(hud), "Nyaned for %u.%us | MIDI:%s | %s",
                     secs, ((now - start_tick) % 1000u) / 100u,
                     muted ? "Muted" : (audio_fd >= 0 ? "Playing" : "No Audio"),
                     mode3d ? "3D GL" : "Classic");
            glDrawText(8, 8, hud, 0xFFFFFFFFu, 0x90072045u);
            glDrawText(8, (int)h - 15, "[3]3D Ribbon  [M]Mute  [Space]Pause  [Esc]Quit",
                       0xFFD0E8FFu, 0x80072045u);
            glSwapBuffers(win);
        }
    }

    music_stop();
    free(bank_data);
    glDestroyContext(ctx);
    ciel_gui_close(win);
    return 0;
}
