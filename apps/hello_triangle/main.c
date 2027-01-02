#include <GL/gl.h>
#include <ciel/api.h>
#include <ciel/string.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

static int choose_size(unsigned *w, unsigned *h)
{
    if (glIsLowMemory()) {
        *w = 340;
        *h = 260;
    } else {
        *w = 480;
        *h = 360;
    }
    return 0;
}

static void draw_backdrop(gl_context_t *ctx)
{
    unsigned w = glGetWidth(ctx), h = glGetHeight(ctx);
    uint32_t *fb = glGetColorBuffer(ctx);
    for (unsigned y = 0; y < h; y++) {
        unsigned t = (y * 256u) / (h ? h : 1u);
        uint32_t c = gl_lerp_rgb(0xFF0D1326u, 0xFF1A2544u, t);
        uint32_t *row = fb + y * w;
        for (unsigned x = 0; x < w; x++)
            row[x] = c;
    }
}

int main(void)
{
    unsigned w = 480, h = 360;
    bool low_mem = glIsLowMemory();
    choose_size(&w, &h);
    int win = ciel_gui_open("Hello Triangle", w, h);
    if (win < 0)
        return 1;
    ciel_gui_size_t sz = {w, h};
    ciel_gui_surface_size(win, &sz);
    if (sz.width && sz.height) {
        w = sz.width;
        h = sz.height;
    }
    unsigned max_w = low_mem ? 260u : 320u;
    unsigned max_h = low_mem ? 195u : 240u;
    unsigned rw = w, rh = h;
    glFitResolution(w, h, max_w, max_h, &rw, &rh);
    gl_context_t *ctx = glCreateContext(rw, rh, GL_CTX_DEPTH);
    if (!ctx) {
        ciel_gui_close(win);
        return 1;
    }
    ciel_gui_timer(win, 16);

    GLfloat angle = 0.0f;
    bool paused = false;
    bool wireframe = false;
    int mode = 0; /* 0 = classic RGB spin, 1 = 3D pyramid, 2 = rainbow fan */
    uint32_t last_tick = glGetTicksMs();
    uint32_t fps_tick = last_tick;
    unsigned frames = 0, fps = 0;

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
                glFitResolution(w, h, max_w, max_h, &rw, &rh);
                glResizeContext(ctx, rw, rh);
            }
        } else if (ev.type == CIEL_GUI_KEY) {
            if (ev.code == CIEL_KEY_ESCAPE || ev.ch == 'q' || ev.ch == 'Q')
                running = false;
            else if (ev.ch == ' ')
                paused = !paused;
            else if (ev.ch == 'w' || ev.ch == 'W')
                wireframe = !wireframe;
            else if (ev.ch == '1')
                mode = 0;
            else if (ev.ch == '2')
                mode = 1;
            else if (ev.ch == '3')
                mode = 2;
        } else if (ev.type == CIEL_GUI_TIMER) {
            uint32_t now = glGetTicksMs();
            GLfloat dt = (GLfloat)(now - last_tick) * 0.001f;
            if (dt > 0.1f) dt = 0.1f;
            last_tick = now;
            if (!paused)
                angle += dt * 62.0f;

            draw_backdrop(ctx);
            glClear(GL_DEPTH_BUFFER_BIT);
            glEnable(GL_DEPTH_TEST);
            if (wireframe) glEnable(GL_WIREFRAME); else glDisable(GL_WIREFRAME);

            glMatrixMode(GL_PROJECTION);
            glLoadIdentity();
            glPerspective(50.0f, (GLfloat)w / (GLfloat)h, 0.2f, 40.0f);

            glMatrixMode(GL_MODELVIEW);
            glLoadIdentity();
            glTranslatef(0.0f, 0.0f, -3.1f);

            if (mode == 0) {
                glDisable(GL_CULL_FACE);
                glRotatef(angle, 0.0f, 1.0f, 0.0f);
                glRotatef(gl_fast_sin(angle * 0.03f) * 14.0f, 1.0f, 0.0f, 0.0f);
                glBegin(GL_TRIANGLES);
                glColor3f(1.0f, 0.18f, 0.22f); glVertex3f( 0.0f,  0.95f, 0.0f);
                glColor3f(0.15f, 0.96f, 0.36f); glVertex3f(-0.98f, -0.72f, 0.0f);
                glColor3f(0.18f, 0.48f, 1.0f); glVertex3f( 0.98f, -0.72f, 0.0f);
                glEnd();
            } else if (mode == 1) {
                glEnable(GL_CULL_FACE);
                glRotatef(22.0f, 1.0f, 0.0f, 0.0f);
                glRotatef(angle, 0.0f, 1.0f, 0.0f);
                glBegin(GL_TRIANGLES);
                /* 4 faces of RGB tetrahedron/pyramid */
                glColor3f(1.0f, 0.22f, 0.24f); glVertex3f( 0.0f,  0.9f,  0.0f);
                glColor3f(0.20f, 0.95f, 0.35f); glVertex3f(-0.85f, -0.65f,  0.85f);
                glColor3f(0.20f, 0.50f, 1.0f); glVertex3f( 0.85f, -0.65f,  0.85f);

                glColor3f(1.0f, 0.22f, 0.24f); glVertex3f( 0.0f,  0.9f,  0.0f);
                glColor3f(0.20f, 0.50f, 1.0f); glVertex3f( 0.85f, -0.65f,  0.85f);
                glColor3f(1.0f, 0.88f, 0.20f); glVertex3f( 0.85f, -0.65f, -0.85f);

                glColor3f(1.0f, 0.22f, 0.24f); glVertex3f( 0.0f,  0.9f,  0.0f);
                glColor3f(1.0f, 0.88f, 0.20f); glVertex3f( 0.85f, -0.65f, -0.85f);
                glColor3f(0.92f, 0.25f, 0.95f); glVertex3f(-0.85f, -0.65f, -0.85f);

                glColor3f(1.0f, 0.22f, 0.24f); glVertex3f( 0.0f,  0.9f,  0.0f);
                glColor3f(0.92f, 0.25f, 0.95f); glVertex3f(-0.85f, -0.65f, -0.85f);
                glColor3f(0.20f, 0.95f, 0.35f); glVertex3f(-0.85f, -0.65f,  0.85f);
                glEnd();
            } else {
                glDisable(GL_CULL_FACE);
                glRotatef(angle * 0.8f, 0.0f, 0.0f, 1.0f);
                glRotatef(gl_fast_sin(angle * 0.04f) * 28.0f, 1.0f, 0.3f, 0.0f);
                glBegin(GL_TRIANGLE_FAN);
                glColor3f(1.0f, 1.0f, 1.0f);
                glVertex3f(0.0f, 0.0f, 0.25f);
                for (int i = 0; i <= 12; i++) {
                    GLfloat a = (GLfloat)i * (6.2831853f / 12.0f);
                    GLfloat r = 0.5f + 0.5f * gl_fast_sin(a);
                    GLfloat g = 0.5f + 0.5f * gl_fast_sin(a + 2.094f);
                    GLfloat b = 0.5f + 0.5f * gl_fast_sin(a + 4.188f);
                    glColor3f(r, g, b);
                    glVertex3f(gl_fast_cos(a) * 1.05f, gl_fast_sin(a) * 1.05f, 0.0f);
                }
                glEnd();
            }

            frames++;
            if (now - fps_tick >= 500) {
                fps = (frames * 1000u) / (now - fps_tick);
                frames = 0;
                fps_tick = now;
            }
            char hud[112];
            snprintf(hud, sizeof(hud), "%u FPS | %u tris | %s | %s",
                     fps, glGetLastTriangles(ctx),
                     mode == 0 ? "Triangle" : mode == 1 ? "Pyramid" : "Color Fan",
                     glGetRendererString(ctx));
            glDrawText(6, 6, hud, 0xFFEAF2FFu, 0xA0080E1Cu);
            glDrawText(6, (int)rh - 13, "[1-3]Mode [W]Wire [Space]Pause",
                       0xFFC4D4F0u, 0x90080E1Cu);
            glSwapBuffersScaled(win, w, h);
        }
    }

    glDestroyContext(ctx);
    ciel_gui_close(win);
    return 0;
}
