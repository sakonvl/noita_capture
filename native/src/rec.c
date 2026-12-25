/* rec.c - the replay buffer.
 *
 * Video runs on the game's clock: one video frame per game tick (every second tick at 30 fps). However slow the game was, the replay
 * is a smooth 60 fps at the speed the scene was meant to have; tracks.c puts the sound on the same clock. The encoder's output is
 * kept in RAM only (Sect), one entry per video frame. Each video frame points at the game data (camera, entities, hitboxes) Lua reported for exactly the game frame
 * whose picture was captured - there is no offset to tune. */
#include "nc.h"
#define ARENA (64u << 20)                                       /* game data of KEEP_SEC at 60 fps with 46 KB per frame: over 1,500 entities */

static const Mode modes[] = {                                    /* mbit: peak bitrate; mb: RAM for the encoded video (KEEP_SEC at the peak rate) */
    { "1080p60", 1920, 1080, 60, 45, 144, 1 },
    { "1080p30", 1920, 1080, 30, 30, 96, 1 },
    { "720p60",  1280, 720,  60, 25, 80, 1 },
    { "270p30",  480,  270,  30, 5,  16, 1 },
    { "off",     1280, 720,  60, 25, 80, 0 },                    /* in-game replays only: 720p is a whole multiple of the game's own pixels */
};
const Mode *g_mode = &modes[0];
VFrame g_vf[VF_RING];
volatile LONG g_nsub = 0, g_nenc = 0;
int g_rec_on = 0;
NcLive g_live;
double g_cap_ms;

static enum { ST_OFF, ST_START, ST_READY, ST_ON, ST_STOP } st = ST_OFF;
static const Mode *want_mode = &modes[0];
static int want_on = 0;
static volatile LONG start_ok;
static HANDLE start_thread, read_thread;
static Enc enc;
static GLuint cap_tex, cap_fbo;
static int g_src_w, g_src_h;
static double t_ok;                                              /* see rec_frame */
static uint32_t snd_pos;                                         /* where the sound of the next tick starts; never goes back */
static int odd, dropped;

static Sect au_mem;
static uint64_t au_total;
static CRITICAL_SECTION au_cs;
static uint8_t *pend; static size_t pend_cap; static volatile LONG pend_len;

static Sect arena; static uint64_t arena_pos;                    /* outside the game's 32-bit address space, like the video */
static int data_fresh, data_age;
static uint32_t data_seq;

static uint8_t thumb[64][THUMB_W * THUMB_H * 4];
static volatile LONG thumb_sec[64];

/* ------------------------------------------------------------------ recording to a file (F10): a copy of the encoded stream */
static struct { volatile LONG want, active; FILE *v, *a; char base[MAX_PATH]; uint32_t apos, end; int fps, rate; } fr;

static DWORD WINAPI mux_main(LPVOID arg)
{
    char *base = (char *)arg, exe[MAX_PATH], cmd[2200], v[MAX_PATH], a[MAX_PATH], ain[MAX_PATH + 80] = "";
    HANDLE p = NULL;
    DWORD code = 1;
    int fps = 60, rate = 48000;
    char *bar = strchr(base, '|');
    if (bar) { sscanf(bar + 1, "%d %d", &fps, &rate); *bar = 0; }
    ffmpeg_path(exe, sizeof exe);
    snprintf(v, sizeof v, "%s.h264", base); snprintf(a, sizeof a, "%s.pcm", base);
    if (GetFileAttributesA(a) != INVALID_FILE_ATTRIBUTES) snprintf(ain, sizeof ain, "-f s16le -ar %d -ac 2 -i \"%s\" -c:a aac -b:a 192k", rate, a);
    snprintf(cmd, sizeof cmd, "\"%s\" -nostdin -hide_banner -loglevel warning -y -f h264 -framerate %d -i \"%s\" %s -c:v copy -movflags +faststart \"%s.mp4\"", exe, fps, v, ain, base);
    if (spawn(cmd, NULL, "ffmpeg_mux_log.txt", NULL, 0, NULL, 0, BELOW_NORMAL_PRIORITY_CLASS, &p)) {
        WaitForSingleObject(p, INFINITE);
        GetExitCodeProcess(p, &code);
        CloseHandle(p);
    }
    if (code == 0) { snprintf(cmd, sizeof cmd, "%s.mp4", base); folder_deliver(cmd, NULL); DeleteFileA(v); DeleteFileA(a); nmsg("video saved: %s.mp4", strrchr(base, '\\') ? strrchr(base, '\\') + 1 : base); }
    else nmsg("could not finish the video, the raw parts are in %s.*", base);
    free(base);
    return 0;
}

static void file_audio(int all)                                  /* the sound of the frames written so far; it is finished a little later than the picture */
{
    static int16_t buf[4096 * 2];
    LONG n;
    const uint32_t fin = audio_final();
    const uint32_t to = !all && (LONG)(fin - fr.end) < 0 ? fin : fr.end;
    while (fr.a && (n = (LONG)(to - fr.apos)) > 0) {
        if (n > 4096) n = 4096;
        audio_read(TR_MAIN, fr.apos, buf, n);
        fwrite(buf, 4, (size_t)n, fr.a);
        fr.apos += (uint32_t)n;
    }
}
static void file_close(void)
{
    char *b;
    int i;
    if (!fr.v) return;
    for (i = 0; fr.a && i < 40 && (LONG)(audio_final() - fr.end) < 0; i++) Sleep(10);
    file_audio(1);
    fclose(fr.v); fr.v = NULL;
    if (fr.a) fclose(fr.a);
    fr.a = NULL;
    b = (char *)malloc(MAX_PATH + 32);
    if (b) { snprintf(b, MAX_PATH + 32, "%s|%d %d", fr.base, fr.fps, fr.rate); CloseHandle(CreateThread(NULL, 0, mux_main, b, 0, NULL)); }
    fr.active = 0;
}
static void file_frame(const VFrame *f, const uint8_t *d, size_t n)      /* reader thread, for every encoded frame */
{
    if (fr.want && !fr.v && f->key) {
        SYSTEMTIME s;
        char p[MAX_PATH + 8], dir[MAX_PATH];
        folder_get(dir, sizeof dir);
        GetLocalTime(&s);
        snprintf(fr.base, sizeof fr.base, "%.200s\\rec_%04d-%02d-%02d_%02d-%02d-%02d", dir, s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
        snprintf(p, sizeof p, "%s.h264", fr.base); fr.v = fopen(p, "wb");
        if (!fr.v) { fr.want = 0; nmsg("cannot write to %s", dir); return; }
        if (f->has_audio) { snprintf(p, sizeof p, "%s.pcm", fr.base); fr.a = fopen(p, "wb"); }
        fr.apos = fr.end = f->apos; fr.fps = g_mode->fps; fr.rate = aud_rate; fr.active = 1;
    }
    if (!fr.v) return;
    if (!fr.want) { file_close(); return; }
    fwrite(d, 1, n, fr.v);
    fr.end = f->apos + (uint32_t)(aud_rate / g_mode->fps);
    file_audio(0);
}
int rec_file_active(void) { return fr.want || fr.active; }
void rec_file_toggle(void)
{
    if (fr.want) { fr.want = 0; nmsg("recording stopped, writing the video..."); return; }
    if (!want_mode->output) { nmsg("video output is off in the mod settings (in-game replays only)"); return; }
    fr.want = 1; want_on = 1;
    nmsg("recording to a file (F10 stops)");
}

/* ------------------------------------------------------------------ encoded frames */
static void commit(const uint8_t *d, size_t n)                   /* au_cs held; d is one complete encoded frame */
{
    VFrame *f = &g_vf[g_nenc % VF_RING];
    uint64_t pos = au_total;
    size_t left = n, i;
    if (n < 6 || g_nenc >= g_nsub + ENC_SLOTS) return;
    f->key = 0;
    for (i = 0; i + 4 < n && i < 256; i++)                       /* a parameter set (type 7) opens every key frame */
        if (!d[i] && !d[i + 1] && d[i + 2] == 1 && (d[i + 3] & 31) == 7) { f->key = 1; break; }
    while (left) {
        uint64_t o = pos % au_mem.size;
        size_t run = left;
        void *view, *p;
        if ((uint64_t)run > au_mem.size - o) run = (size_t)(au_mem.size - o);
        p = sect_map(&au_mem, o, run, 1, &view);
        if (!p) break;
        memcpy(p, d + (n - left), run);
        UnmapViewOfFile(view);
        pos += run; left -= run;
    }
    f->off = au_total; f->len = left ? 0 : (uint32_t)n;
    au_total += n;
    file_frame(f, d, n);
    InterlockedIncrement(&g_nenc);
}

/* ffmpeg's output is a plain H.264 stream; every frame starts with an access unit delimiter (00 00 01 09) */
static DWORD WINAPI reader(LPVOID arg)
{
    HANDLE h = (HANDLE)arg;
    size_t scan = 1;
    DWORD got;
    for (;;) {
        if ((size_t)pend_len + 65536u > pend_cap) {
            uint8_t *p = (uint8_t *)realloc(pend, pend_cap + (1u << 20));
            if (!p) break;
            pend = p; pend_cap += 1u << 20;
        }
        {
            static uint8_t in[65536];
            if (!ReadFile(h, in, sizeof in, &got, NULL) || !got) break;
            EnterCriticalSection(&au_cs);
            memcpy(pend + pend_len, in, got);
        }
        if (pend_len == 0) scan = 1;                             /* the editor took the frame that was waiting */
        pend_len += (LONG)got;
        for (;;) {
            size_t n = (size_t)pend_len, i, cut = 0;
            for (i = scan; i + 3 < n; i++) {
                const uint8_t *z = (const uint8_t *)memchr(pend + i, 9, n - i);
                if (!z) { i = n; break; }
                i = (size_t)(z - pend);
                if (i >= 4 && pend[i - 1] == 1 && !pend[i - 2] && !pend[i - 3]) { cut = pend[i - 4] ? i - 3 : i - 4; if (cut) break; }
            }
            if (!cut) { scan = n > 4 ? n - 3 : 1; break; }
            commit(pend, cut);
            memmove(pend, pend + cut, n - cut);
            pend_len = (LONG)(n - cut);
            scan = 5;
        }
        LeaveCriticalSection(&au_cs);
    }
    EnterCriticalSection(&au_cs);
    if (pend_len) commit(pend, (size_t)pend_len);
    pend_len = 0;
    file_close();
    LeaveCriticalSection(&au_cs);
    return 0;
}

void rec_drain(void)
{
    double t_end = now_sec() + 1.0, t_same = now_sec();
    LONG len = -1;
    if (st != ST_ON) return;
    enc_poll(&enc, 1);
    glFlush();
    while (g_nenc < g_nsub && now_sec() < t_end && !enc.dead) {
        if (pend_len != len || g_nenc < g_nsub - 1) { len = pend_len; t_same = now_sec(); }
        else if (len > 0 && now_sec() - t_same > 0.015) {        /* the newest frame is complete, but nothing follows that would say so */
            EnterCriticalSection(&au_cs);
            if (pend_len == len) { commit(pend, (size_t)len); pend_len = 0; }
            LeaveCriticalSection(&au_cs);
        }
        Sleep(1);
    }
    if (g_nenc < g_nsub) nlog("replay: %ld frames were still being encoded", (long)(g_nsub - g_nenc));
}

LONG rec_oldest(void)
{
    LONG n = g_nenc, i = n - KEEP_SEC * g_mode->fps;
    if (i < 0) i = 0;
    while (i < n && (!g_vf[i % VF_RING].key || !g_vf[i % VF_RING].len || au_total - g_vf[i % VF_RING].off > au_mem.size)) i++;
    return i;
}

int rec_read_au(LONG idx, uint8_t **buf, size_t *cap)
{
    const VFrame *f = &g_vf[idx % VF_RING];
    size_t left = f->len;
    uint64_t pos = f->off;
    if (!left || au_total - f->off > au_mem.size) return 0;
    if (*cap < left + 16u) {
        uint8_t *p = (uint8_t *)realloc(*buf, left + 65536u);
        if (!p) return 0;
        *buf = p; *cap = left + 65536u;
    }
    while (left) {
        uint64_t o = pos % au_mem.size;
        size_t run = left;
        void *view, *p;
        if ((uint64_t)run > au_mem.size - o) run = (size_t)(au_mem.size - o);
        p = sect_map(&au_mem, o, run, 0, &view);
        if (!p) return 0;
        memcpy(*buf + (f->len - left), p, run);
        UnmapViewOfFile(view);
        pos += run; left -= run;
    }
    return (int)f->len;
}

/* ------------------------------------------------------------------ game data */
void rec_submit_game_data(void)                                  /* Lua has filled g_live for the game frame that is about to be drawn */
{
    g_live.h.seq = ++data_seq;
    g_live.h.n_ent = CLAMP(g_live.h.n_ent, 0, MAX_ENT); g_live.h.n_box = CLAMP(g_live.h.n_box, 0, MAX_BOX);
    camera_new_frame();
    data_fresh = 1; data_age = 0;
}

static void store_game_data(VFrame *f)
{
    static uint64_t last_pos; static uint32_t last_len;
    f->seq = data_seq;
    if (data_fresh && arena.h) {
        size_t a = sizeof(NcEnt) * (size_t)g_live.h.n_ent, b = sizeof(NcBox) * (size_t)g_live.h.n_box, n = sizeof(NcHead) + a + b;
        uint8_t *d;
        void *view;
        camera_apply(&g_live.h);
        if ((arena_pos % ARENA) + n > ARENA) arena_pos += ARENA - arena_pos % ARENA;
        d = (uint8_t *)sect_map(&arena, arena_pos % ARENA, n, 1, &view);
        if (d) {
            memcpy(d, &g_live.h, sizeof(NcHead)); memcpy(d + sizeof(NcHead), g_live.ent, a); memcpy(d + sizeof(NcHead) + a, g_live.box, b);
            UnmapViewOfFile(view);
        }
        last_pos = arena_pos; last_len = d ? (uint32_t)n : 0;
        arena_pos += (n + 7u) & ~(size_t)7u;
        data_fresh = 0;
    }
    f->rec = last_pos;
    f->rec_len = data_age <= 3 ? last_len : 0;                   /* no reports: a menu without a world, nothing to draw */
}

int rec_game_data(LONG idx, void *buf)
{
    const VFrame *f = &g_vf[idx % VF_RING];
    void *view;
    const uint8_t *d;
    if (idx < 0 || idx >= g_nsub || idx <= g_nsub - VF_RING || f->rec_len < sizeof(NcHead) || f->rec_len > REC_DATA_MAX || arena_pos - f->rec > ARENA) return 0;
    d = (const uint8_t *)sect_map(&arena, f->rec % ARENA, f->rec_len, 0, &view);
    if (!d) return 0;
    memcpy(buf, d, f->rec_len);
    UnmapViewOfFile(view);
    return (int)f->rec_len;
}

/* ------------------------------------------------------------------ strip thumbnails: one a second, made while recording */
static void on_frame(Enc *e, const uint8_t *px, int64_t idx)     /* writer thread */
{
    LONG sec = (LONG)(idx / e->fps);
    uint8_t *d = thumb[sec & 63];
    const uint8_t *uv = px + (size_t)e->w * (size_t)e->h;
    int x, y, i;
    if (thumb_sec[sec & 63] == sec) return;
    for (y = 0; y < THUMB_H; y++)
        for (x = 0; x < THUMB_W; x++, d += 4) {
            int Y = 0, U = 0, V = 0, r, g, b;
            for (i = 0; i < 16; i++) {
                int sx = ((x * 4 + (i & 3)) * 2 + 1) * e->w / (THUMB_W * 8), sy = ((y * 4 + (i >> 2)) * 2 + 1) * e->h / (THUMB_H * 8);
                const uint8_t *c = uv + (size_t)(sy / 2) * (size_t)e->w + (size_t)(sx & ~1);
                Y += px[(size_t)sy * (size_t)e->w + (size_t)sx]; U += c[0]; V += c[1];
            }
            Y = (Y - 256) * 298; U -= 2048; V -= 2048;
            r = (Y + 459 * V) >> 12; g = (Y - 55 * U - 136 * V) >> 12; b = (Y + 541 * U) >> 12;
            d[0] = (uint8_t)CLAMP(b, 0, 255); d[1] = (uint8_t)CLAMP(g, 0, 255); d[2] = (uint8_t)CLAMP(r, 0, 255); d[3] = 255;
        }
    InterlockedExchange(&thumb_sec[sec & 63], sec);
}
const uint8_t *rec_thumb(LONG sec) { return sec >= 0 && thumb_sec[sec & 63] == sec ? thumb[sec & 63] : NULL; }

/* ------------------------------------------------------------------ start / stop */
void rec_want(int on)
{
    if (on < 0) on = !want_on;
    if (on != want_on) nmsg(on ? "replay buffer ON (F5 opens the editor)" : "replay buffer OFF");
    want_on = on;
    if (!on) fr.want = 0;
}

void rec_set_mode(const char *id)
{
    size_t i;
    for (i = 0; i < sizeof modes / sizeof modes[0]; i++) if (id && !strcmp(modes[i].id, id)) {
        if (want_mode != &modes[i]) nlog("mode: %s", id);
        want_mode = &modes[i];
        if (!want_mode->output) fr.want = 0;
        return;
    }
    nlog("mode: unknown setting '%s' ignored", id ? id : "?");
}

static DWORD WINAPI starter(LPVOID unused)
{
    char codec[400];
    (void)unused;
    enc_probe();
    enc_live_args(codec, sizeof codec, g_mode->fps);
    start_ok = enc_open(&enc, g_mode->w, g_mode->h, g_mode->fps, "", codec, "-flush_packets 1 -f h264 pipe:1", "ffmpeg_log.txt", 1);
    return 0;
}

static void begin_start(void)
{
    int i;
    static int once;
    if (!once) { InitializeCriticalSection(&au_cs); once = 1; }
    if (!arena.h) sect_open(&arena, ARENA);
    g_nsub = g_nenc = 0;
    au_total = 0; pend_len = 0; arena_pos = 0;
    memset(g_vf, 0, sizeof g_vf);
    for (i = 0; i < 64; i++) thumb_sec[i] = -1;
    damage_clear();
    g_mode = want_mode;
    if (au_mem.size != (uint64_t)g_mode->mb << 20) { sect_close(&au_mem); sect_open(&au_mem, (uint64_t)g_mode->mb << 20); }
    odd = dropped = 0; t_ok = 0.0;
    if (!au_mem.h || !arena.h || !gpu_load()) { nmsg("cannot record here, see out/capture_log.txt"); want_on = 0; return; }
    camera_hook();
    audio_want(1);
    start_ok = 0;
    st = ST_START;
    start_thread = CreateThread(NULL, 0, starter, NULL, 0, NULL);        /* starting a process takes 10-50 ms: not on the game's thread */
}

static void step(void)
{
    if (st == ST_OFF && want_on) begin_start();
    if (st == ST_START && WaitForSingleObject(start_thread, 0) == WAIT_OBJECT_0) {
        close_h(&start_thread);
        st = ST_READY;
    }
    if (st == ST_READY) {
        int ok = start_ok;
        if (ok) {
            enc.on_frame = on_frame;
            gpu_enter(1); ok = enc_gl_open(&enc); gpu_leave();
        }
        if (ok) { read_thread = CreateThread(NULL, 0, reader, enc.out_r, 0, NULL); st = ST_ON; nlog("replay buffer: running, %s", g_mode->id); }
        else { enc_close(&enc); st = ST_OFF; want_on = 0; audio_want(0); nmsg("the recorder could not start, see out/capture_log.txt"); }
    }
    if (st == ST_ON && (!want_on || want_mode != g_mode || enc.dead)) {
        if (enc.dead) { want_on = 0; nmsg("the encoder stopped, see out/ffmpeg_log.txt"); }
        gpu_enter(1); enc_finish(&enc); gpu_leave();
        audio_want(0);
        audio_flush();
        st = ST_STOP;
    }
    if (st == ST_STOP && enc_done(&enc) && WaitForSingleObject(read_thread, 0) == WAIT_OBJECT_0) {
        close_h(&read_thread);
        gpu_enter(1); enc_gl_close(&enc); gpu_leave();
        enc_close(&enc);
        st = ST_OFF;
        nlog("replay buffer: stopped (%ld frames, %d skipped)", (long)g_nsub, dropped);
    }
    g_rec_on = st == ST_ON;
}

/* ------------------------------------------------------------------ once per game frame, just before it is presented */
void rec_frame(void *win, double t)
{
    int w, h;
    LARGE_INTEGER a, b, f;
    VFrame *v;
    step();
    if (data_age < 1000) data_age++;
    if (st != ST_ON || !window_px(win, &w, &h) || w < 320 || h < 180) return;       /* a minimized window is 160x28 */

    /* one tick, one 60th of a second of replay. Only more than 62 frames per second (a menu without a limit) are thinned out */
    t_ok = t_ok < t - 0.1 ? t - 0.1 : t_ok;
    if (t < t_ok - 0.05) return;
    t_ok += 1.0 / 62.0;
    if (g_mode->fps == 30 && odd) { odd = 0; audio_tick(snd_pos); snd_pos += (uint32_t)aud_rate / 60u; return; }
    if (!enc_has_slot(&enc)) { dropped++; if (enc.npend) { gpu_enter(0); enc_poll(&enc, 0); gpu_leave(); } return; }
    odd = 1;

    QueryPerformanceCounter(&a);
    audio_tick(snd_pos);
    v = &g_vf[g_nsub % VF_RING];
    v->sw = (uint16_t)w; v->sh = (uint16_t)h;
    v->len = 0; v->apos = snd_pos; v->has_audio = (uint8_t)(audio_attached() && aud_on ? 1 | tracks_on() << 1 : 0);
    store_game_data(v);

    gpu_enter(0);
    enc_poll(&enc, 0);
    if (w != g_src_w || h != g_src_h) {
        if (cap_fbo) { xDeleteFramebuffers(1, &cap_fbo); glDeleteTextures(1, &cap_tex); }
        cap_tex = gpu_tex(GL_RGBA8, w, h, GL_BGRA, 1, NULL);
        cap_fbo = gpu_fbo(cap_tex);
        g_src_w = w; g_src_h = h;
        nlog("window: %dx%d", w, h);
    }
    xBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    xBindFramebuffer(GL_DRAW_FRAMEBUFFER, cap_fbo);
    xBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    enc_submit(&enc, cap_tex, w, h, g_nsub);
    gpu_leave();
    snd_pos += (uint32_t)aud_rate / 60u;
    InterlockedIncrement(&g_nsub);
    QueryPerformanceCounter(&b); QueryPerformanceFrequency(&f);
    g_cap_ms = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart;
}

static double proc_cpu(HANDLE h)
{
    FILETIME c, e, k, u;
    if (!h || !GetProcessTimes(h, &c, &e, &k, &u)) return 0.0;
    return ((double)k.dwHighDateTime + (double)u.dwHighDateTime) * 429.4967296 + ((double)k.dwLowDateTime + (double)u.dwLowDateTime) * 1e-7;
}
void rec_perf(char *out, size_t n)
{
    static double cpu0, t_last;
    double c = proc_cpu(enc.proc), now = now_sec();
    if (st != ST_ON) { snprintf(out, n, "not recording"); cpu0 = c; t_last = now; return; }
    snprintf(out, n, "%s, ffmpeg %.2f cores, %ld video frames, %d skipped, %ld in flight",
             g_mode->id, c >= cpu0 && t_last > 0.0 && now > t_last ? (c - cpu0) / (now - t_last) : 0.0, (long)g_nsub, dropped, (long)(g_nsub - g_nenc));
    cpu0 = c; t_last = now;
}
void rec_status(char *out, size_t n)
{
    static const char *const nm[] = { "off", "starting", "starting", "on", "stopping" };
    snprintf(out, n, "buffer %s (%s) | %ld frames, %d skipped | capture %.2f ms | sound %s%s", nm[st], g_mode->id,
             (long)g_nsub, dropped, g_cap_ms, audio_attached() ? "on" : "off", rec_file_active() ? " | recording to a file" : "");
}
