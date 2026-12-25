/* editor.c - the replay editor. F5 holds the game inside its own SDL_GL_SwapWindow call: no simulation, no pause menu, no sound of
 * the game, until Esc or F5. The recorder's clock is moved by the time spent here, so the pause is not part of any video.
 *
 * Layout in 1/1080 of the window height (S), like the game's own menus: picture 80,156-1360,876, strip of 24 seconds below. */
#include "nc.h"
#define CELLS KEEP_SEC

/* ------------------------------------------------------------------ playback */
static Dec dec;
static GLuint t_pic, t_next, t_mid, t_snap, t_thumb[CELLS];
static int   tex_w, tex_h;
static LONG  first, last, la, lb;                                /* the clip [first, last], the part that loops [la, lb) */
static LONG  cur, want;                                          /* frame on screen (-1: none yet); frame that has to be decoded before the clock runs */
static int   paused, muted, stepping;
static double speed, clock_t0; static LONG clock_f;
static int   smooth = 1;                                         /* slow motion with pictures made in between, if the setting is on */
#define SMOOTH_ON (g_smooth && smooth && !smooth_bad())
static double sm_avg; static int sm_slow;                       /* time per picture; it had to be switched off */
static double sm_last, sm_sum, sm_max; static long sm_n, sm_late;
static double rf_last, rf_sum, rf_max; static long rf_n, rf_late, rf_bad;
static float frac; static LONG next_f;                           /* how far on the way to the next frame; the frame in t_next */

static unsigned tracks = 1u << TR_MAIN;                          /* bit TR_...: what is heard; the main track or any of the others */
static int has_tracks;                                           /* the clip has the separate tracks */
static HWAVEOUT wo; static WAVEHDR wh[4]; static int16_t *wb[4], *pcm; static int pcm_n, pcm_pos, wn;
static double a_t0; static LONG a_f; static int resync;            /* times the sound had to be restarted to match the picture */

static void snd_mix(void) { free(pcm); pcm = clip_audio(first, last + 1, tracks, &pcm_n); if (!pcm) pcm_n = 0; }
static void snd_open(void)
{
    WAVEFORMATEX f = { WAVE_FORMAT_PCM, 2, (DWORD)aud_rate, (DWORD)aud_rate * 4u, 4, 16, 0 };
    int i;
    has_tracks = clip_has_tracks(first, last + 1);
    if (!has_tracks) tracks = 1u << TR_MAIN;
    snd_mix();
    if (!pcm || waveOutOpen(&wo, WAVE_MAPPER, &f, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) { wo = NULL; return; }
    wn = aud_rate / 10;
    for (i = 0; i < 4; i++) {
        wb[i] = (int16_t *)calloc((size_t)wn, 4u);
        memset(&wh[i], 0, sizeof wh[i]);
        wh[i].lpData = (LPSTR)wb[i]; wh[i].dwBufferLength = (DWORD)wn * 4u;
        waveOutPrepareHeader(wo, &wh[i], sizeof(WAVEHDR));
    }
}
static void snd_fill(int ramp)
{
    int i, k;
    for (i = 0; wo && i < 4; i++) {
        int n = CLAMP(pcm_n - pcm_pos, 0, wn);
        if (wh[i].dwFlags & WHDR_INQUEUE || !n) continue;
        memset(wb[i], 0, (size_t)wn * 4u);
        memcpy(wb[i], pcm + (size_t)pcm_pos * 2u, (size_t)n * 4u);
        for (k = 0; ramp && k < 480 && k < n; k++) { wb[i][k * 2] = (int16_t)(wb[i][k * 2] * k / 480); wb[i][k * 2 + 1] = (int16_t)(wb[i][k * 2 + 1] * k / 480); }
        ramp = 0;
        pcm_pos += n;
        waveOutWrite(wo, &wh[i], sizeof(WAVEHDR));
    }
}
static void snd_stop(void) { if (wo) waveOutReset(wo); a_f = -1; }
static void snd_start(LONG f)
{
    snd_stop();
    if (!wo || muted || speed != 1.0) return;
    pcm_pos = (int)((double)(f - first) * aud_rate / g_mode->fps);
    a_t0 = now_sec(); a_f = f;
    snd_fill(1);
}
static void snd_close(void)
{
    int i;
    if (wo) { waveOutReset(wo); for (i = 0; i < 4; i++) { waveOutUnprepareHeader(wo, &wh[i], sizeof(WAVEHDR)); free(wb[i]); } waveOutClose(wo); wo = NULL; }
    free(pcm); pcm = NULL;
}

static void track_toggle(int t)                                  /* the main track holds all the others, so it never plays together with them */
{
    if (t == TR_MAIN) tracks = 1u << TR_MAIN;
    else { tracks = (tracks & ~(1u << TR_MAIN)) ^ (1u << t); if (!tracks) tracks = 1u << TR_MAIN; }
    snd_stop();
    snd_mix();
    if (!paused && cur >= 0) snd_start(cur);
}

static void run_clock(LONG f) { clock_f = f; clock_t0 = now_sec(); }
static void play_from(LONG f) { want = CLAMP(f, first, lb - 1); stepping = 0; snd_stop(); dec_seek(&dec, want, lb, la); }

static void tick(void)
{
    frac = 0.0f;
    if (want >= 0) {
        if (!dec_upload(&dec, want, t_pic)) return;
        cur = want; want = -1;
        run_clock(cur);
        if (!paused) snd_start(cur);
        return;
    }
    if (cur < 0) return;
    if (paused) {                                                /* keep the frames behind the picture ready, so stepping back never waits */
        LONG p = cur, q;
        if (!stepping || !dec_idle(&dec)) return;
        while (p > first && dec_has(&dec, p - 1)) p--;
        q = p - 1;
        if (p > first && cur - p < g_mode->fps / 4) { while (q > first && !g_vf[q % VF_RING].key) q--; dec_seek(&dec, q, p, -1); }
        return;
    }
    {
        const double at = clock_f + (now_sec() - clock_t0) * g_mode->fps * speed;
        LONG target = (LONG)at, f;
        if (target >= lb) { want = la; snd_stop(); tick(); return; }     /* the loop's first frames are already decoded */
        for (f = target; f > cur && !dec_upload(&dec, f, t_pic); f--) {}
        if (f > cur) cur = f;
        if (target - cur > 6) run_clock(cur);                    /* the decoder is behind: wait for it instead of skipping */
        if (g_smooth && smooth && speed < 1.0 && cur == target && cur + 1 < lb) {
            if (next_f != cur + 1 && dec_peek(&dec, cur + 1, t_next)) next_f = cur + 1;
            if (next_f == cur + 1) frac = (float)(at - target);
        }
    }
    if (a_f >= 0) {
        double off = (double)(cur - a_f) / g_mode->fps - (now_sec() - a_t0);
        if (fabs(off) > 0.12) { snd_start(cur); resync++; } else snd_fill(0);
    }
}
static void set_pause(int p)
{
    if (p == paused || cur < 0) return;
    if (p && frac >= 0.5f && dec_upload(&dec, cur + 1, t_pic)) cur++;      /* only real frames stand still: the nearer one */
    paused = p; frac = 0.0f; t_mid = 0;
    if (p) snd_stop();
    else if (stepping || cur >= lb - 1 || cur < la) play_from(cur >= lb - 1 ? la : cur);
    else { run_clock(cur); snd_start(cur); }
}
static void step(int dir)
{
    LONG f = stepping && want >= 0 ? want : cur;                 /* faster than the decoder: count on from the frame that is on its way */
    if (cur < 0 || (want >= 0 && !stepping)) return;
    set_pause(1);
    f += dir;
    if (f < first || f > last) return;
    if (dec_step(&dec, f, t_pic)) { cur = f; want = -1; return; }
    if (!stepping || dec.cur < 0 || f < dec.cur - 40 || f >= dec.end) {
        LONG k = f;
        while (k > first && !g_vf[k % VF_RING].key) k--;
        stepping = 1;
        dec_seek(&dec, k, dir > 0 ? CLAMP(f + g_mode->fps / 4, f + 1, last + 1) : f + 1, -1);
    }
    want = f;                                                    /* shown as soon as it is there */
}
static void cycle_speed(void) { speed = speed > 0.99 ? 0.25 : speed + 0.25; if (cur >= 0) { run_clock(cur); if (!paused) snd_start(cur); } }

/* ------------------------------------------------------------------ interface */
typedef struct { float x0, y0, x1, y1; } Rc;
static float mx, my, S, U; static int click;
static int over(Rc r) { return mx >= r.x0 && mx <= r.x1 && my >= r.y0 && my <= r.y1; }
static Rc text_rc(const char *s, float x, float y, int right) { float w, h; Rc r; font_size(s, U, &w, &h); r.x0 = right ? x * S - w : x * S; r.y0 = y * S; r.x1 = r.x0 + w; r.y1 = r.y0 + h; return r; }
static int button(const char *s, float x, float y, int right, int enabled)
{
    Rc r = text_rc(s, x, y, right);
    int h = enabled && over(r);
    ui_text(s, r.x0, r.y0, U, 1.0f, 1.0f, h ? 0.45f : 1.0f);
    return h && click;
}
static void note(const char *s, float x, float y, int right, float r, float g, float b) { Rc k = text_rc(s, x, y, right); ui_text(s, k.x0, k.y0, U, r, g, b); }

static int  (__cdecl *swap_set)(int), (__cdecl *swap_get)(void);

static ZView zv = { 0.5f, 0.5f, 1.0f }, seen;                     /* set by hand; on screen (the auto cam may differ) */
static Cam cam; static LONG cam_a = -1, cam_b;                   /* made for the part [cam_a, cam_b) */
static int cam_mode = CAM_HIT; static float cam_z = 3.0f;
static uint32_t enemy;                                           /* the one clicked on */
static ZView off; static int jump; static double off_at;          /* the way the view still has to go after a change; z: 1 / zoom */
#define PICKING (cam_on && cam_mode >= CAM_ENEMY)
static int cam_on;
static int grab;                                                 /* the mouse holds: 1 picture, 2 navigator, 3 slider */
static float gx, gy;
#define ZOOMED (zv.z > 1.01f || (cam_on && cam.n))

static float *zoom_now(void) { return cam_on ? &cam_z : &zv.z; } /* the auto cam has a zoom of its own */

static void zoom_mouse(Rc r, int press, int can)                 /* wheel: zoom at the mouse; drag: move; click: choose an enemy */
{
    const float w = r.x1 - r.x0, h = r.y1 - r.y0;
    const int n = in_wheel(), on = can && in_x >= r.x0 && in_x <= r.x1 && in_y >= r.y0 && in_y <= r.y1;
    if (n && on) {
        const float fx = (in_x - r.x0) / w - 0.5f, fy = (in_y - r.y0) / h - 0.5f, z0 = *zoom_now(), z = CLAMP(z0 * powf(1.25f, (float)CLAMP(n, -8, 8)), 1.0f, ZOOM_MAX);
        if (!cam_on) { zv.x += fx / z0 - fx / z; zv.y += fy / z0 - fy / z; }
        *zoom_now() = z; zv = view_clamp(zv); jump = 1;
    }
    if (press && on && PICKING) {
        const uint32_t e = cur >= 0 ? cam_pick(cur, seen, (in_x - r.x0) / w, (in_y - r.y0) / h) : 0;
        if (e) { enemy = e; cam_a = -1; jump = 1; }
    } else if (press && on && !cam_on && zv.z > 1.0f) { grab = 1; gx = in_x; gy = in_y; }
    if (!in_held && !press) grab = 0;
    if (grab == 1) { zv.x -= (in_x - gx) / (w * zv.z); zv.y -= (in_y - gy) / (h * zv.z); zv = view_clamp(zv); gx = in_x; gy = in_y; }
}

/* A change by hand moves the picture there quickly instead of jumping. Position and 1 / zoom go together: the place under the mouse stays under it. */
static ZView glide(ZView to)
{
    const double t = now_sec();
    ZView v = to;
    float k;
    if (jump) { off.x = seen.x - to.x; off.y = seen.y - to.y; off.z = 1.0f / seen.z - 1.0f / to.z; off_at = t; jump = 0; }
    k = expf(-(float)(t - off_at) / 0.055f);
    if (k < 0.004f) return to;
#ifdef NC_DUMP
    nlog("glide: %.0f ms, zoom %.2f of %.2f, at %.3f %.3f", (t - off_at) * 1000.0, 1.0f / (1.0f / to.z + off.z * k), to.z, to.x + off.x * k, to.y + off.y * k);
#endif
    v.x += off.x * k; v.y += off.y * k; v.z = 1.0f / (1.0f / to.z + off.z * k);
    return view_clamp(v);
}

static void picture(Rc r, float edge)
{
    if (cur >= 0) {
        cam.z = cam_z;
        seen = glide(cam_on ? cam_at(&cam, cur, t_mid ? frac : 0.0f, zv) : zv);
        g_marked = PICKING ? enemy : 0;
        view_draw(t_mid, t_pic, tex_w, tex_h, cur, frac, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, seen);
        g_marked = 0;
    }
    else {
        glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, t_snap); glColor4f(1, 1, 1, 1);
        glBegin(GL_QUADS); glTexCoord2f(0, 1); glVertex2f(r.x0, r.y0); glTexCoord2f(1, 1); glVertex2f(r.x1, r.y0); glTexCoord2f(1, 0); glVertex2f(r.x1, r.y1); glTexCoord2f(0, 0); glVertex2f(r.x0, r.y1); glEnd();
        glDisable(GL_TEXTURE_2D);
    }
    if (edge > 0.0f) { float t = 2.0f * S, c = 0.8f * edge; ui_frame(r.x0 - t, r.y0 - t, r.x1 + t, r.y1 + t, t, c, c, c, 1.0f); }
}

/* the whole picture in small with a frame around what is shown, as in Photoshop: drag the frame, the slider, or use the wheel */
static void navigator(int act)
{
    const float w = seen.z > 0.0f ? 1.0f / seen.z : 1.0f;
    const Rc box = { 1380.0f * S, 204.0f * S, 1842.0f * S, 838.0f * S }, t = { 1389.0f * S, 213.0f * S, 1833.0f * S, 462.75f * S };
    const Rc bar = { 1389.0f * S, 520.0f * S, 1833.0f * S, 532.0f * S };
    const float len = bar.x1 - bar.x0, at = bar.x0 + len * logf(*zoom_now()) / logf(ZOOM_MAX);
    char s[80];
    int i;
    ui_rect(box.x0 - 3 * S, box.y0 - 3 * S, box.x1 + 3 * S, box.y1 + 3 * S, 1, 1, 1, 1); ui_rect(box.x0, box.y0, box.x1, box.y1, 0, 0, 0, 1);
    if (cur >= 0) { if (t_mid) smooth_draw(t_mid, t.x0, t.y0, t.x1, t.y1); else gpu_draw_nv12(t_pic, tex_w, tex_h, t.x0, t.y0, t.x1, t.y1); }
    {
        const float tw = t.x1 - t.x0, th = t.y1 - t.y0, x = t.x0 + (seen.x - w * 0.5f) * tw, y = t.y0 + (seen.y - w * 0.5f) * th;
        ui_frame(x, y, x + w * tw, y + w * th, 2.0f * S, 1.0f, 0.2f, 0.2f, 1);
    }
    if (act && click && !cam_on && over(t)) { grab = 2; if (zv.z < 1.01f) zv.z = 2.0f; }
    if (act && click && my > bar.y0 - 12 * S && my < bar.y1 + 12 * S && mx > bar.x0 - 6 * S && mx < bar.x1 + 6 * S) grab = 3;
    if (grab > 1) jump = 1;
    if (grab == 2) { zv.x = (mx - t.x0) / (t.x1 - t.x0); zv.y = (my - t.y0) / (t.y1 - t.y0); }
    if (grab == 3) *zoom_now() = powf(ZOOM_MAX, CLAMP((mx - bar.x0) / len, 0.0f, 1.0f));
    zv = view_clamp(zv);
    snprintf(s, sizeof s, "Zoom: %.1fx", seen.z);
    note(s, 1389, 475, 0, 1, 1, 1);
    if (button("Reset", 1833, 475, 1, act)) { zv.x = zv.y = 0.5f; zv.z = 1.0f; cam_z = 3.0f; jump = 1; click = 0; }
    ui_rect(bar.x0, bar.y0 + 4 * S, bar.x1, bar.y1 - 4 * S, 0.5f, 0.5f, 0.5f, 1); ui_rect(at - 5 * S, bar.y0 - 6 * S, at + 5 * S, bar.y1 + 6 * S, 1, 1, 1, 1);
    note("Auto Cam (K):", 1389, 550, 0, 0.6f, 0.6f, 0.6f);
    for (i = 0; i < CAM_MODES; i++) {
        snprintf(s, sizeof s, "%s %s", cam_on && cam_mode == i ? "[x]" : "[ ]", g_cam_name[i]);
        if (button(s, 1389, 583.0f + 33.0f * (float)i, 0, act)) {
            if (cam_on && cam_mode == i) cam_on = 0; else { cam_on = 1; cam_mode = i; cam_a = -1; }
            jump = 1; click = 0;
        }
    }
    if (!cam_on) return;
    if (PICKING && !enemy) note("Click an enemy in the replay.", 1389, 790, 0, 1, 1, 0.4f);
    else if (!cam.n) note(cam_mode == CAM_HIT ? "No hits in this part." : cam_mode == CAM_SHOTS ? "No shots in this part." : "Not in this part.", 1389, 790, 0, 0.6f, 0.6f, 0.6f);
    else if (cam_mode != CAM_MINA && cam_mode != CAM_ENEMY && button(cam_mode == CAM_HIT ? "Show the hit" : "Show the shot", 1389, 790, 0, act)) { if (paused) set_pause(0); play_from(cam.go); click = 0; }
}

void editor_run(void *win)
{
    int w, h, i, run = 1, confirm = 0, panel = 0, damage = 0, vs, vs_changed = 0, sel, end = -1, undo = 0, last_cell = -1, c0, fps, ok;
    double t_open = now_sec(), t_frame, t_click = 0.0, t_block = 0.0, key_next[2] = { 0, 0 }, fs_t = 0.0;
    float fs = 0.0f, fs_from = 0.0f, fs_to = 0.0f;
    LONG cell0;
    HMODULE sdl = GetModuleHandleA("SDL2.dll");
    void (__cdecl *win_size)(void *, int *, int *) = NULL;

    if (!real_poll || !gpu_load() || !window_px(win, &w, &h)) return;
    S = (float)h / 1080.0f; if ((float)w < 1920.0f * S) S = (float)w / 1920.0f;
    U = 3.0f * S;
    fps = g_mode->fps;
    gpu_enter(1);
    rec_drain();
    last = g_nenc - 1; first = rec_oldest();
    ok = last - first >= fps / 2;
    if (!ok) { gpu_leave(); nmsg("nothing recorded yet (F6 switches the replay buffer on)"); return; }
    InterlockedExchange(&aud_on, 0);
    audio_flush();
    audio_pause_game(1);
    in_editor_begin();
    if (sdl) {
        *(void **)&win_size = (void *)GetProcAddress(sdl, "SDL_GetWindowSize");
        *(void **)&swap_set = (void *)GetProcAddress(sdl, "SDL_GL_SetSwapInterval"); *(void **)&swap_get = (void *)GetProcAddress(sdl, "SDL_GL_GetSwapInterval");
    }
    if (win_size) { int ww = 0, hh = 0; win_size(win, &ww, &hh); if (ww > 0 && hh > 0) { in_sx = (float)w / (float)ww; in_sy = (float)h / (float)hh; } }
    vs = swap_get ? swap_get() : 1;                              /* the display paces the editor */
    if (vs != 1 && swap_set) vs_changed = swap_set(1) == 0;
    timeBeginPeriod(1);

    /* the frozen game picture, shown until the first replay frame is decoded */
    if (t_snap) glDeleteTextures(1, &t_snap);
    t_snap = gpu_tex(GL_RGBA8, w, h, GL_BGRA, 1, NULL);
    xBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
    if (tex_w != g_mode->w || tex_h != g_mode->h) {
        if (t_pic) glDeleteTextures(1, &t_pic);
        tex_w = g_mode->w; tex_h = g_mode->h;
        t_pic = gpu_tex(GL_R8, tex_w, tex_h * 3 / 2, GL_RED, 0, NULL);
        if (t_next) { glDeleteTextures(1, &t_next); t_next = 0; }
    }
    cell0 = last + 1 - CELLS * fps;                              /* the strip: the newest 24 s, one cell per second */
    c0 = first > cell0 ? (int)((first - cell0) / fps) : 0;
    for (i = 0; i < CELLS; i++) {
        const uint8_t *t = i >= c0 ? rec_thumb((cell0 + i * fps + fps / 2) / fps) : NULL;
        if (!t_thumb[i]) t_thumb[i] = gpu_tex(GL_RGBA8, THUMB_W, THUMB_H, GL_BGRA, 1, NULL);
        glBindTexture(GL_TEXTURE_2D, t_thumb[i]);
        if (t) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, THUMB_W, THUMB_H, GL_BGRA, GL_UNSIGNED_BYTE, t);
        else { static uint8_t grey[THUMB_W * THUMB_H * 4]; memset(grey, 40, sizeof grey); glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, THUMB_W, THUMB_H, GL_BGRA, GL_UNSIGNED_BYTE, grey); }
    }
    cat_reset();
    memset(&dec, 0, sizeof dec);
    cur = want = -1; paused = muted = stepping = 0; speed = 1.0; a_f = -1; frac = 0.0f; t_mid = 0; next_f = -1;
    sm_avg = 0.0;
    smooth_new_clip();
    zv.x = zv.y = 0.5f; zv.z = 1.0f; seen = zv; grab = 0; in_wheel();
    cam_a = -1; cam_free(&cam); enemy = 0; jump = 0; off_at = 0.0;
    if (!t_next) t_next = gpu_tex(GL_R8, tex_w, tex_h * 3 / 2, GL_RED, 0, NULL);
#ifdef NC_DUMP
    if (GetFileAttributesA("mods/noita_capture/out/smooth_test") != INVALID_FILE_ATTRIBUTES) smooth_test(first, last);
#endif
    sel = c0; la = first; lb = last + 1;
    snd_open();
    if (dec_open(&dec, g_mode->w, g_mode->h, DEC_SLOTS, 0)) play_from(la); else nlog("editor: the decoder could not start");
    exp_state = EXP_IDLE;
    nlog("editor: open, frames %ld-%ld (%.1f s), ready after %.0f ms", (long)first, (long)last, (double)(last - first + 1) / fps, (now_sec() - t_open) * 1000.0);
    t_frame = now_sec();

    while (run) {
        const float pitch = 1765.0f / CELLS * S, left = 78.0f * S, y0 = 956.0f * S, y1 = 996.0f * S;
        int cell = -1, ui, k;
        float e, ox, oy, pw, ph;
        char s[MAX_PATH + 40];
        Rc pic;

        run = in_editor_pump();
        mx = in_x; my = in_y; click = in_click();
        if (in_key(SC_F5)) run = 0;
        if (in_key(SC_ESC)) { if (confirm) confirm = 0; else if (fs_to > 0.5f) { fs_from = fs; fs_to = 0.0f; fs_t = now_sec(); } else run = 0; }
        if (in_key(SC_TAB) && !confirm) { fs_from = fs; fs_to = fs_to < 0.5f; fs_t = now_sec(); }
        if (in_key(SC_E) && g_mode->output && exp_state != EXP_RUN && fs_to < 0.5f) confirm = 1;
        k = in_key(SC_ENTER);
        if (!confirm) {
            if (in_key(SC_SPACE)) set_pause(!paused);
            if (in_key(SC_M)) { muted = !muted; if (muted) snd_stop(); else if (!paused && cur >= 0) snd_start(cur); }
            for (i = 0; i < 2; i++) {
                int sc = i ? SC_RIGHT : SC_LEFT;
                double t = now_sec();
                if (in_key(sc)) { step(i ? 1 : -1); key_next[i] = t + 0.4; }
                else if (in_down[sc] && t >= key_next[i]) { step(i ? 1 : -1); key_next[i] = t + 0.05; }
            }
        }
        tick();
        {   /* playback that does not move: say why */
            static LONG seen; static double since; static int told;
            double t = now_sec();
            if (cur != seen || (paused && want < 0)) { seen = cur; since = t; told = 0; }
            else if (t - since > 1.0 && !told && lb - la > 1) {
                int have = 0;
                for (i = 0; i < DEC_SLOTS; i++) have += dec.slot[i].idx > cur && dec.slot[i].idx <= cur + 8;
                told = 1;
                nlog("editor: playback stands still: cur %ld want %ld loop %ld-%ld paused %d stepping %d | decoder head %ld next %ld range %ld-%ld loop %ld, %ld in flight, eof %ld, %d of the next 8 ready",
                     (long)cur, (long)want, (long)la, (long)lb, paused, stepping, (long)dec.head, (long)dec.cur, (long)dec.from, (long)dec.end, (long)dec.loop_a, (long)(dec.fh - dec.ft), (long)dec.eof, have);
            }
        }
        exp_pump(0.010);                                         /* first: it uses the same textures for its pictures */
        t_mid = frac > 0.0f && smooth_open(tex_w, tex_h) ? smooth_make(t_pic, t_next, cur, frac) : 0;
        xBindFramebuffer(GL_FRAMEBUFFER, 0);

        /* Tab: the picture moves between its place and the whole window in half a second */
        { float p = (float)CLAMP((now_sec() - fs_t) / 0.5, 0.0, 1.0); fs = fs_from + (fs_to - fs_from) * p; }
        e = fs < 0.5f ? 4.0f * fs * fs * fs : 1.0f - powf(2.0f - 2.0f * fs, 3.0f) * 0.5f;
        ui = fs < 0.001f;
        pw = fminf((float)w, (float)h * 16.0f / 9.0f); ph = pw * 9.0f / 16.0f; ox = ((float)w - pw) * 0.5f; oy = ((float)h - ph) * 0.5f;
        pic.x0 = 80.0f * S + (ox - 80.0f * S) * e;           pic.y0 = 156.0f * S + (oy - 156.0f * S) * e;
        pic.x1 = 1360.0f * S + (ox + pw - 1360.0f * S) * e;  pic.y1 = 876.0f * S + (oy + ph - 876.0f * S) * e;

#ifdef NC_DUMP
        static int want; if (in_key(SC_F6)) want = 1;                /* tests: click on the next enemy that shoots */
        if (want && cur >= 0) { float ax, ay; if (cam_aim(cur, seen, &ax, &ay)) { want = 0; in_x = pic.x0 + ax * (pic.x1 - pic.x0); in_y = pic.y0 + ay * (pic.y1 - pic.y0); mx = in_x; my = in_y; click = 1; } }
#endif
        zoom_mouse(pic, click, !confirm && !(ui && panel && panel < 3 && in_x > 1200.0f * S));
        if (!confirm && in_key(SC_N)) panel = panel == 3 ? 0 : 3;
        if (!confirm && in_key(SC_K)) { cam_on = !cam_on; jump = 1; if (PICKING && !enemy && ui) panel = 3; }
        if (cam_on && (cam_a != la || cam_b != lb)) { cam_a = la; cam_b = lb; cam_build(&cam, cam_mode, enemy, la, lb - 1); }
        if (!ui) { mx = my = -1e4f; click = 0; }

        gpu_2d(w, h);
        glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
        g_dim = 1.0f;
        if (ui) picture(pic, 1.0f);
        g_dim = 1.0f - e;
        if (e < 0.999f) {
            int act = !confirm;
            /* status and hints */
            snprintf(s, sizeof s, "%s%s", paused ? "PAUSED   " : "", muted || speed != 1.0 ? "MUTED" : "");
            note(s, 80, 114, 0, 1.0f, 1.0f, 0.4f);
            if (exp_state == EXP_RUN) { snprintf(s, sizeof s, "Exporting... %d%%", exp_percent()); note(s, 1360, 114, 1, 0.5f, 1.0f, 0.5f); }
            else if (exp_state == EXP_OK) { snprintf(s, sizeof s, "Exported: %s", exp_name); note(s, 1360, 114, 1, 0.5f, 1.0f, 0.5f); }
            else if (exp_state == EXP_FAIL) note("Export failed (see out/ffmpeg_export_log.txt)", 1360, 114, 1, 1.0f, 0.4f, 0.4f);
            else note("Fullscreen (Tab)", 1360, 114, 1, 0.6f, 0.6f, 0.6f);
            note("Pause (Space)     Mute (M)     Frame Back/Forward (Arrow Left/Right)", 80, 892, 0, 0.6f, 0.6f, 0.6f);
            snprintf(s, sizeof s, "%d%%", (int)(speed * 100.0 + 0.5));
            if (button(s, 1357, 895, 1, act)) { cycle_speed(); click = 0; }
            if (g_smooth && speed < 1.0 && button(smooth_bad() ? "Smooth: Not Supported" : smooth ? "Smooth: On" : sm_slow ? "Smooth: Off (GPU too slow)" : "Smooth: Off", 1267, 895, 1, act)) { smooth = !smooth; sm_avg = 0.0; sm_slow = 0; click = 0; }
            if (button("Toggle Hitbox Data", 1842, 35, 1, act)) { panel = panel == 1 ? 0 : 1; click = 0; }
            if (button("Audio Tracks", 1842, 95, 1, act)) { panel = panel == 2 ? 0 : 2; click = 0; }
            if (button("Damage Logs", 1842, 65, 1, act)) { damage = !damage; click = 0; }
            if (button("Navigator (N)", 1842, 125, 1, act)) { panel = panel == 3 ? 0 : 3; click = 0; }
            if (!g_mode->output) note("In-game replays only", 1842, 894, 1, 0.6f, 0.6f, 0.6f);
            else if (button("Export MP4 Video (E)", 1842, 894, 1, act && exp_state != EXP_RUN)) { confirm = 1; click = 0; }

            /* the strip: click = start, double click = end */
            for (i = 0; i < CELLS; i++) {
                float x = left + (float)i * pitch, x1 = x + pitch - 2.0f * S;
                Rc r = { x, y0, x + pitch - 0.5f, y1 };
                if (act && over(r)) cell = i;
                ui_image(t_thumb[i], x, y0, x1, y1, i < sel || i < c0 || (end >= 0 && i > end) ? 0.3f : 1.0f);
            }
            if (cell >= 0) ui_frame(left + (float)cell * pitch, y0, left + (float)(cell + 1) * pitch - 2.0f * S, y1, 2.0f * S, 1, 1, 1, 0.9f);
            ui_frame(left + (float)sel * pitch, y0, left + (float)(sel + 1) * pitch - 2.0f * S, y1, 3.0f * S, 1, 1, 1, 1);
            if (end >= 0) ui_frame(left + (float)end * pitch, y0, left + (float)(end + 1) * pitch - 2.0f * S, y1, 3.0f * S, 1, 1, 1, 1);
            if (cur >= 0) { float x = left + (float)(cur - cell0) / (float)fps * pitch; ui_rect(x - 1.5f * S, y0 - 6.0f * S, x + 1.5f * S, y1 + 6.0f * S, 1.0f, 0.2f, 0.2f, 1); }
            if (cell >= 0 && click) {
                int c = cell < c0 ? c0 : cell;
                double t = now_sec();
                if (c == last_cell && t - t_click < 0.4) {
                    if (c >= undo) { sel = undo; end = c; } else { sel = c; end = -1; }      /* the first click of the pair is undone */
                    last_cell = -1;
                } else { undo = sel; sel = c; end = -1; last_cell = c; t_click = t; }
                la = CLAMP(cell0 + sel * fps, first, last);
                lb = end >= 0 ? CLAMP(cell0 + (end + 1) * fps, la + 1, last + 1) : last + 1;
                paused = 0;
                play_from(la);
                click = 0;
            }

            if (panel == 3) navigator(act);
            else if (panel) {
                ui_rect(1203.0f * S, 204.0f * S, 1843.0f * S, 514.0f * S, 1, 1, 1, 1); ui_rect(1208.0f * S, 209.0f * S, 1838.0f * S, 509.0f * S, 0, 0, 0, 1);
                note(panel == 1 ? "Hitbox Data" : "Audio Tracks", 1231, 219, 0, 1, 1, 1);
                for (i = 0; panel == 2 && i < TR_N; i++) {
                    const float y = 257.0f + 33.0f * (float)i;
                    snprintf(s, sizeof s, "%s %s", tracks >> i & 1u ? "[x]" : "[ ]", i ? g_tr_name[i] : "Main Mix (All)");
                    if (i && !has_tracks) note(s, 1231, y, 0, 0.45f, 0.45f, 0.45f);
                    else if (button(s, 1231, y, 0, act)) track_toggle(i);
                }
                if (panel == 2 && !has_tracks) note("No separate tracks in this replay", 1231, 425, 0, 0.6f, 0.6f, 0.6f);
                for (i = 0; panel == 1 && i < CAT_N; i++) {
                    snprintf(s, sizeof s, "%s %s", g_cat[i] ? "[x]" : "[ ]", g_cat_name[i]);
                    if (button(s, 1231, 257.0f + 33.0f * (float)i, 0, act)) g_cat[i] = !g_cat[i];
                }
                if (button("[Hide]", 1231, 463, 0, act)) panel = 0;
            }
            if (damage && !panel) {
                LONG j = -1;
                damage_panel(S, first, last, cur < 0 ? la : cur, confirm ? -1e4f : mx, my, click, &j);
                if (j >= 0) {
                    if (j < la || j >= lb) { la = first; lb = last + 1; sel = c0; end = -1; }
                    if (paused) { stepping = 1; snd_stop(); dec_goto(&dec, j); want = j; }
                    else play_from(j);
                }
            }
            if (confirm) {
                const float bx = ((float)w - 200.0f * U) * 0.5f, by = ((float)h - 60.0f * U) * 0.5f;      /* the clip is exported the way it is shown, with every track */
                int yes;
                ui_rect(bx - 2 * U, by - 2 * U, bx + 202 * U, by + 62 * U, 1, 1, 1, 1); ui_rect(bx, by, bx + 200 * U, by + 60 * U, 0, 0, 0, 1);
                note("Export this clip as MP4?", bx / S + 24, by / S + 18, 0, 1, 1, 1);
                if (speed < 0.99) snprintf(s, sizeof s, "At %d%% speed%s", (int)(speed * 100.0 + 0.5), ZOOMED ? ", zoomed in as shown" : "");
                else snprintf(s, sizeof s, "%s", ZOOMED ? "Zoomed in as shown" : "");
                if (s[0]) note(s, bx / S + 24, by / S + 57, 0, 0.6f, 0.6f, 0.6f);
                yes = button("[ Yes ]", bx / S + 60, by / S + 111, 0, 1) || k;
                if (yes) exp_start(la, lb, speed, SMOOTH_ON, zv, cam_on ? &cam : NULL);
                if (button("[ No ]", bx / S + 330, by / S + 111, 0, 1) || yes) confirm = 0;
                xBindFramebuffer(GL_FRAMEBUFFER, 0);
            }
        }
        g_dim = 1.0f;
        if (!ui) picture(pic, 1.0f - e);
        gpu_2d_end();
        if (in_key(SC_F9)) screenshot(win, 1);
        {
            double t = now_sec(), dt;
            real_swap(win);
            {   /* how evenly the menu and slow motion run */
                const double t = now_sec();
                if (rf_last > 0.0) { const double d = t - rf_last; rf_n++; rf_sum += d; if (d > rf_max) rf_max = d; if (d > 0.020) rf_late++; if (d > 0.034) rf_bad++; }
                rf_last = t;
                if (t_mid && sm_last > 0.0) { const double d = t - sm_last; sm_n++; sm_sum += d; if (d > sm_max) sm_max = d; if (d > 0.020) sm_late++; }
                if (t_mid && sm_last > 0.0 && exp_state != EXP_RUN) sm_avg += (t - sm_last - sm_avg) * 0.02;
                sm_last = t_mid ? t : 0.0;
                if (sm_avg > 0.025) { smooth = 0; sm_avg = 0.0; sm_slow = 1; nlog("editor: smooth slow motion is too slow on this graphics card, switched off"); }
            }
            dt = now_sec() - t;
            t_block += (dt - t_block) * 0.05;                    /* no vsync: pace to 60 fps here */
            while (t_block < 0.002 && (dt = now_sec() - t_frame) < 1.0 / 60.0) if (1.0 / 60.0 - dt > 0.002) Sleep(1);
            t_frame = now_sec();
        }
    }

    exp_abort();
    snd_close();
    dec_close(&dec);
    if (vs_changed) swap_set(vs);
    timeEndPeriod(1);
    gpu_leave();
    in_editor_end();
    audio_pause_game(0);
    if (g_rec_on) InterlockedExchange(&aud_on, 1);
    if (rf_n) nlog("editor: %ld pictures, %.1f per second, longest %.1f ms, %ld over 20 ms, %ld over 34 ms", rf_n, (double)rf_n / rf_sum, rf_max * 1000.0, rf_late, rf_bad);
    rf_n = rf_late = rf_bad = 0; rf_sum = rf_max = rf_last = 0.0;
    if (sm_n) nlog("editor: %ld smooth slow motion pictures, %.1f per second, longest %.1f ms, %ld over 20 ms", sm_n, (double)sm_n / sm_sum, sm_max * 1000.0, sm_late);
    sm_n = sm_late = 0; sm_sum = sm_max = sm_last = 0.0;
    nlog("editor: closed after %.1f s, sound realigned %d times", now_sec() - t_open, resync);
    resync = 0;
}
