/* export.c - MP4 export. The clip is decoded again, the overlay is drawn by the same code as in the replay, and the result goes
 * through the recorder's own encoder path. Runs inside the editor's loop, a few frames per screen refresh. */
#include "nc.h"

int exp_state = EXP_IDLE;
char exp_name[MAX_PATH];
static Dec dec;
static Enc enc;
static GLuint t_in, t_next, t_pic, fbo;
static LONG a, b, next, total;                                    /* clip [a, b); next of total pictures in the video */
static LONG in_f, next_f;                                        /* the frames in t_in and t_next */
static double rate;                                              /* speed of the clip in the video */
static ZView zoom; static Cam cam;                                /* a copy: the replay may go on with another part */
static int mid;                                                  /* make the pictures in between */
static HANDLE prep;                                              /* the thread that gets everything ready */
static volatile LONG prep_ok;
static double t_last;
static char out_path[MAX_PATH * 2];

/* Sound belonging to video frames [from, to). Every frame knows where its sound starts, one frame after the other. */
int clip_has_tracks(LONG from, LONG to)
{
    for (; from < to; from++) if (g_vf[from % VF_RING].has_audio & 2) return 1;
    return 0;
}
int16_t *clip_audio(LONG from, LONG to, unsigned tracks, int *frames)
{
    int16_t part[4096 * 2];
    const int per = aud_rate / g_mode->fps, total = (int)(to - from) * per;
    int16_t *pcm = (int16_t *)calloc((size_t)total + 1u, 4u);
    int any = 0, t, p, q;
    LONG i;
    *frames = total;
    for (i = from; pcm && i < to; i++) {
        const VFrame *f = &g_vf[i % VF_RING];
        int16_t *d = pcm + (size_t)(i - from) * (size_t)per * 2u;
        if (!f->has_audio) continue;
        any = 1;
        for (t = 0; t < TR_N; t++) {
            if (!(tracks >> t & 1u)) continue;
            for (p = 0; p < per; p += 4096) {
                const int m = per - p < 4096 ? per - p : 4096;
                audio_read(t, f->apos + (uint32_t)p, part, m);
                for (q = 0; q < m * 2; q++) { int v = d[p * 2 + q] + part[q]; d[p * 2 + q] = (int16_t)CLAMP(v, -32768, 32767); }
            }
        }
    }
    if (!any) { free(pcm); pcm = NULL; }
    return pcm;
}

int exp_percent(void) { return total > 0 ? (int)(100 * (int64_t)next / total) : 0; }

static void pcm_path(int t, char *p, size_t n) { snprintf(p, n, "%.240s\\clip_%d.pcm", g_out, t); }

static void cleanup(void)
{
    int i;
    char p[MAX_PATH];
    if (prep) { WaitForSingleObject(prep, INFINITE); close_h(&prep); }
    dec_close(&dec);
    if (enc.gl_ok) { InterlockedExchange(&enc.stop, 2); if (enc.thread) { if (WaitForSingleObject(enc.thread, 2000) == WAIT_TIMEOUT) TerminateProcess(enc.proc, 1); WaitForSingleObject(enc.thread, INFINITE); } enc_gl_close(&enc); }
    enc_close(&enc);
    if (fbo) xDeleteFramebuffers(1, &fbo);
    if (t_in) glDeleteTextures(1, &t_in);
    if (t_next) glDeleteTextures(1, &t_next);
    if (t_pic) glDeleteTextures(1, &t_pic);
    fbo = t_in = t_next = t_pic = 0;
    for (i = 0; i < TR_N; i++) { pcm_path(i, p, sizeof p); DeleteFileA(p); }
}

/* not on the game's thread: reading the sound of a long clip and starting two processes takes a while */
static DWORD WINAPI prepare(LPVOID unused)
{
    char dir[MAX_PATH], stem[101], p[MAX_PATH], in[TR_N * (MAX_PATH + 50)] = "", map[TR_N * 110] = "", more[sizeof in + sizeof map + 60] = "", codec[500], out[MAX_PATH * 2 + 80];
    size_t room;
    int n, frames, t, ni = 0, nm = 0, na = 0, sep;
    (void)unused;
    folder_get(dir, sizeof dir);
    room = strlen(dir) < 230 ? 250 - strlen(dir) : 20;           /* Windows allows 259 characters in all */
    name_make(stem, room < sizeof stem ? room : sizeof stem, (int)((total + g_mode->fps / 2) / g_mode->fps));
    for (n = 1; n < 1000; n++) {
        char num[16] = "";
        if (n > 1) snprintf(num, sizeof num, "_%d", n);
        snprintf(exp_name, sizeof exp_name, "%s%s.mp4", stem, num);
        snprintf(out_path, sizeof out_path, "%s\\%s", dir, exp_name);
        if (GetFileAttributesA(out_path) == INVALID_FILE_ATTRIBUTES) break;
    }
    sep = clip_has_tracks(a, b);
    for (t = 0; t < TR_N; t++) {                                 /* every chosen track is an audio stream of its own */
        int16_t *pcm = !t || sep ? clip_audio(a, b, 1u << t, &frames) : NULL;
        FILE *f;
        pcm_path(t, p, sizeof p);
        if (pcm && (f = fopen(p, "wb"))) {
            fwrite(pcm, 4, (size_t)frames, f); fclose(f);
            ni += snprintf(in + ni, sizeof in - (size_t)ni, "-f s16le -ar %d -ac 2 -i \"%s\" ", (int)(aud_rate * rate + 0.5), p);     /* slowed like a tape: deeper */
            nm += snprintf(map + nm, sizeof map - (size_t)nm, "-map %d:a -metadata:s:a:%d title=%s -metadata:s:a:%d handler_name=%s -disposition:a:%d %s ", na + 1, na, g_tr_name[t], na, g_tr_name[t], na, na ? "0" : "default");
            na++;
        }
        free(pcm);
    }
    if (na) snprintf(more, sizeof more, "%s-map 0:v %s-c:a aac -ar %d -b:a 192k", in, map, aud_rate);
    enc_file_args(codec, sizeof codec, g_mode->fps);
    snprintf(out, sizeof out, "-movflags +faststart \"%s\"", out_path);
    if (!enc_open(&enc, g_mode->w, g_mode->h, g_mode->fps, more, codec, out, "ffmpeg_export_log.txt", 0)) return 0;
    prep_ok = dec_open(&dec, g_mode->w, g_mode->h, 12, 1);
    return 0;
}

void exp_start(LONG from, LONG to, double speed, int smooth, ZView v, const Cam *follow)
{
    if (exp_state == EXP_RUN || to <= from || !g_mode->output) return;
    a = from; b = to; next = 0; rate = speed; zoom = v; cam_free(&cam);
    if (follow && follow->n) {
        const size_t n = (size_t)follow->n * 4u;
        cam = *follow;
        cam.x = (float *)malloc(n); cam.y = (float *)malloc(n); cam.w = (float *)malloc(n);
        if (cam.x && cam.y && cam.w) { memcpy(cam.x, follow->x, n); memcpy(cam.y, follow->y, n); memcpy(cam.w, follow->w, n); } else cam_free(&cam);
    }
    mid = smooth && speed < 1.0;
    total = (LONG)((to - from) / speed + 0.5);
    in_f = next_f = -1; prep_ok = 0;
    memset(&enc, 0, sizeof enc);
    prep = CreateThread(NULL, 0, prepare, NULL, 0, NULL);
    exp_state = prep ? EXP_RUN : EXP_FAIL;
}

static void begin(void)                                          /* the part that needs OpenGL */
{
    close_h(&prep);
    if (!prep_ok || !enc_gl_open(&enc)) { cleanup(); exp_state = EXP_FAIL; nlog("export: could not start"); return; }
    t_in = gpu_tex(GL_R8, g_mode->w, g_mode->h * 3 / 2, GL_RED, 0, NULL);
    t_pic = gpu_tex(GL_RGBA8, g_mode->w, g_mode->h, GL_BGRA, 1, NULL);
    fbo = gpu_fbo(t_pic);
    if (mid) { t_next = gpu_tex(GL_R8, g_mode->w, g_mode->h * 3 / 2, GL_RED, 0, NULL); mid = smooth_open(g_mode->w, g_mode->h); }
    dec_seek(&dec, a, b, -1);
    t_last = now_sec();
}

void exp_pump(double budget)
{
    double t = now_sec();
    int made = 0;
    if (exp_state != EXP_RUN) return;
    if (prep) { if (WaitForSingleObject(prep, 0) == WAIT_OBJECT_0) begin(); return; }
    enc_poll(&enc, 0);
    while (next < total && !enc.dead && now_sec() - t < budget && made < 4) {        /* made: the graphics card has to show the replay as well */
        const double at = next * rate + 1e-6;
        const LONG f = a + (LONG)at < b ? a + (LONG)at : b - 1;
        const float frac = mid && f + 1 < b && at - (LONG)at > 0.01 ? (float)(at - (LONG)at) : 0.0f;
        GLuint pic = 0;
        if (!enc_has_slot(&enc) || (in_f != f && !dec_has(&dec, f)) || (frac > 0.0f && next_f != f + 1 && !dec_has(&dec, f + 1))) {
            if (now_sec() - t + 0.001 >= budget || (enc.npend && !enc_has_slot(&enc))) break;
            glFlush();
            Sleep(1);
            continue;
        }
        if (in_f != f) { if (!dec_upload(&dec, f, t_in)) { enc.dead = 1; break; } in_f = f; }
        if (frac > 0.0f) {
            if (next_f != f + 1) { if (!dec_peek(&dec, f + 1, t_next)) { enc.dead = 1; break; } next_f = f + 1; }
            pic = smooth_make(t_in, t_next, f, frac);
            made++;
        }
        xBindFramebuffer(GL_FRAMEBUFFER, fbo);
        gpu_2d(g_mode->w, g_mode->h);
        view_draw(pic, t_in, g_mode->w, g_mode->h, f, frac, 0, 0, (float)g_mode->w, (float)g_mode->h, cam.n ? cam_at(&cam, f, pic ? frac : 0.0f, zoom) : zoom);
        gpu_2d_end();
        glDisable(GL_BLEND);
        enc_submit(&enc, t_pic, g_mode->w, g_mode->h, next);
        next++;
        t_last = now_sec();
    }
    if (next >= total) enc_finish(&enc);
    if (enc.dead || (next < total && now_sec() - t_last > 10.0)) {
        nlog("export: failed at frame %ld of %ld", (long)next, (long)total);
        TerminateProcess(enc.proc, 1); WaitForSingleObject(enc.proc, 1000);
        cleanup();
        DeleteFileA(out_path);
        exp_state = EXP_FAIL;
    } else if (next >= total && enc_done(&enc) && WaitForSingleObject(enc.proc, 0) == WAIT_OBJECT_0) {
        DWORD code = 1;
        GetExitCodeProcess(enc.proc, &code);
        cleanup();
        exp_state = code ? EXP_FAIL : EXP_OK;
        if (code) DeleteFileA(out_path); else folder_deliver(out_path, exp_name);
        nlog("export: %s, %ld frames, %d%% speed%s, exit code %lu", out_path, (long)total, (int)(rate * 100.0 + 0.5), mid ? " smooth" : "", (unsigned long)code);
    }
}

void exp_abort(void)
{
    if (exp_state == EXP_RUN && prep) { WaitForSingleObject(prep, INFINITE); close_h(&prep); }
    if (exp_state == EXP_RUN) { if (enc.proc) TerminateProcess(enc.proc, 1); if (enc.proc) WaitForSingleObject(enc.proc, 1000); cleanup(); DeleteFileA(out_path); nlog("export: cancelled"); }
    exp_state = EXP_IDLE;
}
