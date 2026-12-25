/* harness.c - a stand-in for the game: opens an SDL/OpenGL window, draws boxes at positions that follow from the frame number, reports
 * them like hitbox.lua does and drives the recorder with real key events. See run_tests.sh.
 *   harness <mod dir> <mode> <seconds> <window w> <window h> <lag: 0|1> <f10: 0|1> */
#include "../src/nc.h"
#include "scene.h"
int __cdecl SDL_Init(unsigned); void *__cdecl SDL_CreateWindow(const char *, int, int, int, int, unsigned); void *__cdecl SDL_GL_CreateContext(void *);
void __cdecl SDL_GL_SwapWindow(void *); int __cdecl SDL_PollEvent(void *); int __cdecl SDL_PushEvent(void *); int __cdecl SDL_GL_SetSwapInterval(int); void __cdecl SDL_Quit(void);
#undef EXPORT
__declspec(dllimport) int cap_init(const char *); __declspec(dllimport) NcLive *cap_live(void); __declspec(dllimport) const char *cap_submit(void);
__declspec(dllimport) void cap_mode(const char *); __declspec(dllimport) void cap_save_dir(const char *); __declspec(dllimport) void cap_buffer(int); __declspec(dllimport) void cap_damage(const char *, const char *, double, int);
__declspec(dllimport) void cap_press(int, double); __declspec(dllimport) int cap_label(const char *);

static void key(int sc) { int e[14] = { 0 }; e[0] = 0x300; e[2] = 1; ((uint8_t *)e)[12] = 1; e[4] = sc; SDL_PushEvent(e); e[0] = 0x301; ((uint8_t *)e)[12] = 0; SDL_PushEvent(e); }
static DWORD WINAPI user(LPVOID a)                               /* works the editor: screenshots while playing, paused, stepping, playing again */
{
    int i;
    (void)a;
    if (getenv("NC_WHOLE")) { Sleep(1500); key(SC_F9); Sleep(300); key(SC_E); Sleep(200); key(SC_ENTER); return 0; }      /* just export everything */
    if (!getenv("NC_LOOPTEST")) {
    Sleep(1000); key(SC_F9); Sleep(400); key(SC_F9); Sleep(300); key(SC_SPACE); Sleep(150); key(SC_F9); Sleep(150);
    for (i = 0; i < 24; i++) { key(SC_LEFT); Sleep(40); if (i % 6 == 5) { Sleep(100); key(SC_F9); Sleep(100); } }
    for (i = 0; i < 9; i++) { key(SC_RIGHT); Sleep(40); } Sleep(100); key(SC_F9); Sleep(150);
    key(SC_SPACE); Sleep(500); key(SC_F9); Sleep(300);
    } else Sleep(1200);
    cap_press(14380976, 0); cap_press(14380976, 0.15);           /* double click on the first second of the strip: it loops */
    if (getenv("NC_LOOPTEST")) { Sleep(500); for (i = 0; i < 16; i++) { key(SC_F9); Sleep(90); } return 0; }
    Sleep(700); key(SC_F9); Sleep(250); key(SC_F9); Sleep(1400); key(SC_F9); Sleep(200);
    for (i = 0; i < 6; i++) { cap_press(15900976, 0); Sleep(130 + i * 60); cap_press(17300976, 0); Sleep(170); } Sleep(300); key(SC_F9); Sleep(250); key(SC_F9);
    cap_press(15900976, 0.0); Sleep(500); key(SC_F9); Sleep(200);
    if (!getenv("NC_NO_EXPORT")) { key(SC_E); Sleep(100); key(SC_ENTER); }
    return 0;
}
static double nowt(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }
static int cmpd(const void *a, const void *b) { double d = *(const double *)a - *(const double *)b; return d < 0 ? -1 : d > 0; }
static void rect(float x0, float y0, float x1, float y1) { glVertex2f(x0, y0); glVertex2f(x1, y0); glVertex2f(x1, y1); glVertex2f(x0, y1); }

int main(int c, char **v)
{
    int W = atoi(v[4]), H = atoi(v[5]), lag = atoi(v[6]), f10 = atoi(v[7]), n, i, total = atoi(v[3]) * 60, lab;
    static double ft[2][20000]; int nf[2] = { 0, 0 };
    void *win; double t, tn; NcLive *L;
    timeBeginPeriod(1);
    SDL_Init(0x20);
    win = SDL_CreateWindow("noita_capture test", 100, 60, W, H, 2 | 0x10 | 8);
    {   /* behind everything else and without taking the focus */
        HWND hw; SDL_GL_CreateContext(win); SDL_GL_SetSwapInterval(0); hw = WindowFromDC(wglGetCurrentDC());
        SetWindowPos(hw, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    }
    if (cap_init(v[1]) != 1) { puts("cap_init failed"); return 1; }
    if (getenv("NC_SAVE_DIR")) {                                 /* a text file with the folder, UTF-8 */
        static char d[900];
        FILE *f = fopen(getenv("NC_SAVE_DIR"), "rb");
        if (f) { fread(d, 1, sizeof d - 1, f); fclose(f); cap_save_dir(d); }
    }
    cap_mode(v[2]); L = cap_live(); lab = cap_label("Test");
    tn = nowt();
    for (n = 0; n < total + 120; n++) {
        int ev[14]; Scene s; const char *m;
        double w0 = nowt();
        while (SDL_PollEvent(ev)) { if (ev[0] == 0x100) return 2; if (ev[0] == 0x200 && (ev[3] & 255) == 7) { ShowWindow(WindowFromDC(wglGetCurrentDC()), SW_SHOWNOACTIVATE); puts("  WINDOW MINIMIZED BY SOMEBODY, results of this run do not count"); } if (0) printf("  frame %d: window event %d (%d x %d)\n", n, ev[3] & 255, ev[4], ev[5]); }
        if (n == 120) { cap_buffer(1); }
        if (f10 && n == 240) key(SC_F10);
        if (f10 && n == total) key(SC_F10);
        scene_at(n, &s);
        while (nowt() - w0 < 0.005) {}                            /* the game's own work */
        if (lag && n > 200 && n % 97 == 0) Sleep(70);
        glViewport(0, 0, W, H); glMatrixMode(GL_PROJECTION); glLoadIdentity(); glOrtho(0, 1920, 1080, 0, -1, 1); glMatrixMode(GL_MODELVIEW); glLoadIdentity();
        glClearColor(0.1f, 0.12f, 0.1f, 1); glClear(GL_COLOR_BUFFER_BIT);
        glBegin(GL_QUADS);
        for (i = 0; i < 16; i++) { float k = (n >> i) & 1 ? 1.0f : 0.0f; glColor3f(k, k, k); rect((float)i * 80, 0, (float)i * 80 + 80, 80); }
        glColor3f(0.2f, 0.2f, 1.0f);
        for (i = 0; i < N_BOX; i++) rect(s.px[i][0], s.px[i][1], s.px[i][2], s.px[i][3]);
        glEnd();
        L->h.cx = s.cx; L->h.cy = s.cy; L->h.cw = CAM_W; L->h.ch = CAM_H; L->h.n_ent = N_BOX; L->h.n_box = N_BOX; L->lua_ms = 0;
        for (i = 0; i < N_BOX; i++) {
            L->ent[i].eid = (uint32_t)i + 1; L->ent[i].born = 1; L->ent[i].kind = K_ENEMY; L->ent[i].nbox = 1; L->ent[i].label = (uint16_t)lab;
            L->ent[i].x = s.w[i][0]; L->ent[i].y = s.w[i][1];
            L->box[i].x0 = s.w[i][0]; L->box[i].y0 = s.w[i][1]; L->box[i].x1 = s.w[i][2]; L->box[i].y1 = s.w[i][3];
        }
        {   /* a crowd outside the picture: many projectiles with trails, some with hitboxes */
            static int crowd = -1;
            if (crowd < 0) crowd = getenv("NC_CROWD") ? atoi(getenv("NC_CROWD")) : 0;
            for (i = 0; i < crowd; i++) {
                NcEnt *e = &L->ent[N_BOX + i];
                e->eid = 1000u + (uint32_t)i; e->born = 1; e->kind = K_PROJ_ENEMY; e->label = 0; e->nbox = i < 200;
                e->x = 3000.0f + (float)(i % 40) * 9.0f + (float)(n % 50); e->y = -300.0f + (float)(i / 40) * 9.0f;
                if (i < 200) { NcBox *b = &L->box[N_BOX + i]; b->x0 = e->x - 2; b->y0 = e->y - 2; b->x1 = e->x + 2; b->y1 = e->y + 2; }
            }
            L->h.n_ent += crowd; L->h.n_box += crowd < 200 ? crowd : 200;
        }
        if (n % 200 == 150) cap_damage("shotgunner", "Shotgunner", 12.0, 5);
        m = cap_submit(); if (m) printf("  msg: %s\n", m);
        if (n == total + 60) {
            cap_press(SC_ESC, atof(getenv("NC_EDIT") ? getenv("NC_EDIT") : "17")); key(SC_F5);
        }
        if (n == total + 60) CreateThread(NULL, 0, user, (LPVOID)MAKELONG(W, H), 0, NULL);
        SDL_GL_SwapWindow(win);
        tn += 1.0 / 60.0; t = nowt();
        if (t > tn + 0.05) tn = t;
        while ((t = nowt()) < tn) if (tn - t > 0.002) Sleep(1);
        { static double last; double d = (t - last) * 1000; int k = n > 180; last = t; if (n > 118 && n < 200 && d > 18) printf("  start-up hitch: frame %d, %.1f ms\n", n, d); if (n > 5 && n < total && d < 300 && !(n > 118 && n < 180)) ft[k][nf[k]++] = d; }
    }
    for (i = 0; i < 2; i++) { double a = 0; int k, o = 0; for (k = 0; k < nf[i]; k++) { a += ft[i][k]; o += ft[i][k] > 20; } qsort(ft[i], (size_t)nf[i], 8, cmpd);
        printf("  %s: %d frames, avg %.3f ms, p99 %.2f, max %.2f, over 20 ms: %d\n", i ? "recording" : "idle     ", nf[i], a / nf[i], ft[i][nf[i] * 99 / 100], ft[i][nf[i] - 1], o); }
    cap_buffer(0);
    for (i = 0; i < 90; i++) { SDL_GL_SwapWindow(win); Sleep(10); }
    Sleep(500);
    SDL_Quit();
    return 0;
}
