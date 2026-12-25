/* enc.c - sends pictures to an ffmpeg encoder with as little work on the game's thread as possible.
 *
 * Game thread:   one shader pass (RGB -> NV12 at the output size) and one asynchronous read into a mapped buffer. No waiting,
 *                no pixel touched by the CPU.
 * Writer thread: waits for the frame's mark in the mapped memory, then writes the frame from there straight into the pipe.
 * If the encoder cannot keep up, all buffers are busy and the caller skips the frame; the game never waits. */
#include "nc.h"

volatile LONG g_encoder = -1;
static const struct { const char *name, *live, *file; } encoders[] = {
    { "h264_nvenc", "-c:v h264_nvenc -preset p2 -tune ll -rc vbr -cq 20 -b:v 0 -bf 0 -rc-lookahead 0 -zerolatency 1 -delay 0 -aud 1",
                    "-c:v h264_nvenc -preset p5 -tune hq -rc vbr -cq 19 -b:v 0" },
    { "h264_amf",   "-c:v h264_amf -usage lowlatency -quality speed -rc cqp -qp_i 20 -qp_p 22 -bf 0 -aud 1",
                    "-c:v h264_amf -usage transcoding -quality quality -rc cqp -qp_i 18 -qp_p 20" },
    { "h264_qsv",   "-c:v h264_qsv -preset veryfast -global_quality 21 -bf 0 -look_ahead 0 -async_depth 1 -aud 1",
                    "-c:v h264_qsv -preset medium -global_quality 19" },
    { "libx264",    "-c:v libx264 -preset ultrafast -tune zerolatency -crf 20 -bf 0 -aud 1",
                    "-c:v libx264 -preset veryfast -crf 18" },
};
#define N_ENC ((int)(sizeof encoders / sizeof encoders[0]))

/* a throw-away encode per candidate: the only reliable way to know whether this ffmpeg, driver and GPU work together */
void enc_probe(void)
{
    char exe[MAX_PATH], cmd[1200];
    int i;
    if (g_encoder >= 0) return;
    ffmpeg_path(exe, sizeof exe);
    for (i = 0; i < N_ENC - 1; i++) {
        HANDLE p = NULL;
        DWORD code = 1;
        snprintf(cmd, sizeof cmd, "\"%s\" -nostdin -hide_banner -loglevel error -f lavfi -i color=s=256x256:d=0.1 -pix_fmt nv12 %s -f null -", exe, encoders[i].live);
        if (!spawn(cmd, NULL, NULL, NULL, 0, NULL, 0, BELOW_NORMAL_PRIORITY_CLASS, &p)) break;
        if (WaitForSingleObject(p, 8000) == WAIT_TIMEOUT) TerminateProcess(p, 1);
        GetExitCodeProcess(p, &code);
        CloseHandle(p);
        if (code == 0) break;
    }
    InterlockedExchange(&g_encoder, i);
    nlog("encoder: %s%s", encoders[i].name, i == N_ENC - 1 ? " (no GPU encoder works here, encoding on the CPU)" : "");
}

void enc_live_args(char *out, size_t n, int fps)                 /* a key frame every 1/3 s keeps jumping and stepping back quick */
{
    snprintf(out, n, "%s -g %d -maxrate %dM -bufsize %dM", encoders[g_encoder].live, fps / 3, g_mode->mbit, g_mode->mbit);
}
void enc_file_args(char *out, size_t n, int fps) { snprintf(out, n, "%s -g %d", encoders[g_encoder].file, fps); }

static DWORD WINAPI writer(LPVOID arg)
{
    Enc *e = (Enc *)arg;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);     /* almost no CPU time, but it frees the buffers */
    for (;;) {
        EncJob j;
        const volatile uint8_t *a, *b;
        size_t rows;
        int ms = 0;
        if (e->qt == e->qh) {
            if (e->stop) break;
            WaitForSingleObject(e->ev, 50);
            continue;
        }
        BARRIER();
        j = e->q[(unsigned)e->qt % ENC_SLOTS];
        rows = e->bytes + (size_t)e->w;
        a = e->map[j.slot]; b = a + rows;
        while ((a[0] != j.mark || a[e->w - 1] != j.mark || b[0] != j.mark || b[e->w - 1] != j.mark) && ms < 3000) {
            Sleep(1); ms++;
            if (e->stop > 1) break;
        }
        if (ms >= 3000) { nlog("encoder: the GPU did not deliver a frame within 3 s"); e->dead = 1; }
        if (!e->dead && e->stop < 2) {
            if (!write_all(e->in_w, (const uint8_t *)a + e->w, e->bytes)) e->dead = 1;
            if (e->dead) nlog("encoder: ffmpeg closed its input, see the ffmpeg logs in out/");
            else if (e->on_frame) e->on_frame(e, (const uint8_t *)a + e->w, j.idx);
        }
        InterlockedExchange(&e->busy[j.slot], 0);
        InterlockedIncrement(&e->qt);
    }
    close_h(&e->in_w);                                           /* end of input: ffmpeg finishes the stream */
    return 0;
}

/* starts ffmpeg. Slow (a process start), so the recorder calls it from a worker thread. */
int enc_open(Enc *e, int w, int h, int fps, const char *more_in, const char *codec, const char *out, const char *logname, int want_stdout)
{
    char exe[MAX_PATH], cmd[8192];
    memset(e, 0, sizeof *e);
    e->w = w; e->h = h; e->fps = fps; e->bytes = (size_t)w * (size_t)h * 3u / 2u;
    ffmpeg_path(exe, sizeof exe);
    /* The colour tags on the INPUT matter: with tags on the output only, ffmpeg inserts a software scaler that "converts" nv12 to
     * nv12 on every core it can get (measured at 1080p60: 5.6 cores with, 0.05 without). */
    snprintf(cmd, sizeof cmd,
             "\"%s\" -hide_banner -loglevel warning -nostats -y -filter_threads 1 -f rawvideo -pix_fmt nv12 -video_size %dx%d -framerate %d "
             "-color_range tv -colorspace bt709 -color_primaries bt709 -color_trc bt709 -i pipe:0 %s %s "
             "-color_range tv -colorspace bt709 -color_primaries bt709 -color_trc bt709 -fps_mode passthrough %s",
             exe, w, h, fps, more_in, codec, out);
    nlog("encoder: %s", cmd);
    if (!spawn(cmd, NULL, logname, &e->in_w, (DWORD)e->bytes * 2u, want_stdout ? &e->out_r : NULL, 1u << 20, NORMAL_PRIORITY_CLASS, &e->proc)) return 0;
    e->ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    return 1;
}

int enc_gl_open(Enc *e)
{
    GLsizeiptr n = (GLsizeiptr)(e->bytes + 2u * (size_t)e->w);
    const GLbitfield fl = GL_MAP_READ_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
    int i;
    while (glGetError()) {}
    e->tex = gpu_tex(GL_R8, e->w, e->h * 3 / 2 + 2, GL_RED, 0, NULL);
    e->fbo = gpu_fbo(e->tex);
    if (!e->fbo) { nlog("encoder: cannot render to an 8-bit texture"); return 0; }
    xGenBuffers(ENC_SLOTS, e->pbo);
    e->persistent = xBufferStorage != NULL && !getenv("NC_NO_PERSISTENT");
    for (i = 0; i < ENC_SLOTS; i++) {
        xBindBuffer(GL_PIXEL_PACK_BUFFER, e->pbo[i]);
        if (e->persistent) {
            xBufferStorage(GL_PIXEL_PACK_BUFFER, n, NULL, fl | GL_CLIENT_STORAGE_BIT);
            e->map[i] = (uint8_t *)xMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, n, fl);
        } else {
            xBufferData(GL_PIXEL_PACK_BUFFER, n, NULL, GL_STREAM_READ);
            e->map[i] = (uint8_t *)calloc(1, (size_t)n);
        }
        if (!e->map[i] || glGetError()) { nlog("encoder: no memory for the read-back buffers"); e->gl_ok = 1; enc_gl_close(e); return 0; }
    }
    e->tmp = 0;
    if (e->persistent && gpu_has_compute() && e->w % 32 == 0) {
        xGenBuffers(1, &e->tmp);
        xBindBuffer(GL_PIXEL_PACK_BUFFER, e->tmp);
        xBufferStorage(GL_PIXEL_PACK_BUFFER, n, NULL, 0);        /* stays in the memory of the graphics card */
        if (glGetError()) { xDeleteBuffers(1, &e->tmp); e->tmp = 0; }
    }
    xBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    e->gl_ok = 1;
    e->thread = CreateThread(NULL, 0, writer, e, 0, NULL);
    nlog("encoder: %dx%d at %d fps, %s read-back", e->w, e->h, e->fps, e->tmp ? "compute" : e->persistent ? "persistently mapped" : "copied");
    return e->thread != NULL;
}

/* the writer thread must have ended */
void enc_gl_close(Enc *e)
{
    int i;
    if (!e->gl_ok) return;
    for (i = 0; i < ENC_SLOTS; i++) {
        if (e->persistent && e->map[i]) { xBindBuffer(GL_PIXEL_PACK_BUFFER, e->pbo[i]); xUnmapBuffer(GL_PIXEL_PACK_BUFFER); }
        else free(e->map[i]);
        e->map[i] = NULL;
    }
    xBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    xDeleteBuffers(ENC_SLOTS, e->pbo);
    if (e->tmp) xDeleteBuffers(1, &e->tmp);
    e->tmp = 0;
    if (e->fbo) xDeleteFramebuffers(1, &e->fbo);
    glDeleteTextures(1, &e->tex);
    e->gl_ok = 0;
}

static void enqueue(Enc *e, const EncJob *j)
{
    e->q[(unsigned)e->qh % ENC_SLOTS] = *j;
    BARRIER();
    InterlockedIncrement(&e->qh);
    SetEvent(e->ev);
}

/* only without persistent mapping: copy out the reads the GPU has certainly finished */
void enc_poll(Enc *e, int all)
{
    int i;
    for (i = 0; i < e->npend; i++) e->age[e->pend[i].slot]++;
    while (e->npend && (all || e->age[e->pend[0].slot] > 3)) {
        EncJob j = e->pend[0];
        size_t n = e->bytes + 2u * (size_t)e->w;
        void *p;
        xBindBuffer(GL_PIXEL_PACK_BUFFER, e->pbo[j.slot]);
        p = xMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, (GLsizeiptr)n, GL_MAP_READ_BIT);
        if (p) { memcpy(e->map[j.slot], p, n); xUnmapBuffer(GL_PIXEL_PACK_BUFFER); }
        xBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        memmove(&e->pend[0], &e->pend[1], sizeof(EncJob) * (size_t)--e->npend);
        enqueue(e, &j);
    }
}

int enc_has_slot(Enc *e)
{
    int i;
    for (i = 0; i < ENC_SLOTS; i++) if (!e->busy[i]) return 1;
    return 0;
}

void enc_submit(Enc *e, GLuint src, int sw, int sh, int64_t idx)
{
    EncJob j;
    int s = 0;
    while (s < ENC_SLOTS && e->busy[s]) s++;
    if (s == ENC_SLOTS) return;
    e->busy[s] = 1;
    j.slot = s; j.idx = idx; j.mark = (uint8_t)(1u + e->nmark++ % 251u);   /* 251 frames until a mark repeats, 8 buffers: no stale match */
    if (e->tmp) { gpu_to_nv12_buffer(src, sw, sh, e->w, e->h, j.mark, e->tmp, e->pbo[s]); enqueue(e, &j); return; }
    xBindFramebuffer(GL_FRAMEBUFFER, e->fbo);
    gpu_to_nv12(src, sw, sh, e->w, e->h, j.mark);
    xBindBuffer(GL_PIXEL_PACK_BUFFER, e->pbo[s]);
    glReadPixels(0, 0, e->w, e->h * 3 / 2 + 2, GL_RED, GL_UNSIGNED_BYTE, NULL);
    xBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    if (e->persistent) enqueue(e, &j);
    else { e->age[s] = 0; e->pend[e->npend++] = j; }
}

void enc_finish(Enc *e)
{
    if (e->stop) return;
    enc_poll(e, 1);
    InterlockedExchange(&e->stop, 1);
    SetEvent(e->ev);
}
int enc_done(Enc *e) { return !e->thread || WaitForSingleObject(e->thread, 0) == WAIT_OBJECT_0; }

/* everything but the GL objects */
void enc_close(Enc *e)
{
    InterlockedExchange(&e->stop, 2);
    if (e->ev) SetEvent(e->ev);
    if (e->thread) { if (WaitForSingleObject(e->thread, 3000) == WAIT_TIMEOUT) { TerminateProcess(e->proc, 1); WaitForSingleObject(e->thread, INFINITE); } close_h(&e->thread); }
    close_h(&e->in_w); close_h(&e->out_r); close_h(&e->proc); close_h(&e->ev);
}
