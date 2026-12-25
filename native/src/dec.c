/* dec.c - one ffmpeg process decodes for as long as the editor is open. It gets a plain H.264 stream, so a jump is nothing but
 * feeding it from another key frame; no process start, no timestamps. Frames come out in the order they went in, so every
 * decoded picture is known by its frame number - that is what keeps the hitboxes on the right picture. */
#include "nc.h"
#define HIST 16                                                  /* frames behind the one on screen that are kept while playing */
#define AHEAD 10                                                 /* frames in the decoder at most: what a jump has to throw away */
#define TAIL 2                                                   /* throw-away frames after the last one that is wanted */

static LONG key_before(LONG i) { while (i > 0 && !g_vf[i % VF_RING].key) i--; return i; }

static DWORD WINAPI feeder(LPVOID arg)
{
    static const uint8_t aud[6] = { 0, 0, 0, 1, 9, 0xF0 };       /* makes the decoder see that the last frame is complete */
    Dec *d = (Dec *)arg;
    uint8_t *buf = NULL;
    size_t cap = 0;
    int pass = 0;                                                /* about to start the loop again */
    while (!d->quit) {
        DecFed f = { 0, -1, 0, 0 };
        int n, tail = 0;
        EnterCriticalSection(&d->cs);
        if (pass && d->cur >= 0 && d->loop_a >= 0 && d->end - d->loop_a <= d->nslots - HIST) {       /* a short loop that is all there: nothing to do */
            LONG k;
            int i, have = 0;
            for (k = d->loop_a; k < d->end; k++) for (i = 0; i < d->nslots; i++) have += d->slot[i].idx == k;
            if (have == d->end - d->loop_a) { LeaveCriticalSection(&d->cs); Sleep(5); continue; }
        }
        pass = 0;
        if (d->cur >= 0 && d->fh - d->ft < (d->one_shot ? DEC_FED - 2 : AHEAD)) {
            f.idx = d->cur; f.gen = d->gen; f.want = d->cur >= d->from;
            f.pos = d->loop_a >= 0 ? d->lap * (d->end - d->loop_a) + d->cur - d->loop_a : d->cur;
            if (++d->cur >= d->end) {
                if (d->loop_a >= 0) { d->from = d->loop_a; d->cur = key_before(d->loop_a); pass = 1; d->lap++; }
                else { d->cur = -1; tail = 1; }
            }
        }
        LeaveCriticalSection(&d->cs);
        if (f.idx < 0) { Sleep(1); continue; }
        n = rec_read_au(f.idx, &buf, &cap);
        if (n) {
            d->fed[(unsigned)d->fh % DEC_FED] = f;
            BARRIER();
            InterlockedIncrement(&d->fh);
            if (!write_all(d->in_w, buf, (size_t)n)) break;
        }
        if (tail && d->one_shot) break;
        if (tail) {                                              /* the decoder keeps the newest frames back: push them out with a key frame nobody looks at */
            LONG k = key_before(f.idx);
            int i, ok = 1;
            for (i = 0; i < TAIL && ok; i++) {
                DecFed x = { -1, 0, 0, 0 };
                if (!(n = rec_read_au(k, &buf, &cap))) break;
                d->fed[(unsigned)d->fh % DEC_FED] = x;
                BARRIER();
                InterlockedIncrement(&d->fh);
                ok = write_all(d->in_w, buf, (size_t)n);
            }
            if (!ok || !write_all(d->in_w, aud, sizeof aud)) break;
        }
    }
    if (d->one_shot) close_h(&d->in_w);
    free(buf);
    return 0;
}

/* how many frames until x is shown, when playing on from the frame on screen (NEVER: never) */
#define NEVER (1L << 30)
static LONG ahead(const Dec *d, LONG x)
{
    if (x < 0 || (d->loop_a >= 0 && x >= d->end)) return NEVER;
    if (x >= d->head) return x - d->head;
    return d->loop_a >= 0 && x >= d->loop_a ? d->end - d->head + x - d->loop_a : NEVER;
}

/* where frame f goes: a slot number, -1 = not needed, -2 = no room yet. Playing: the frames that come next are kept (limit), the
 * other HIST slots hold what was shown last, for stepping back. */
static int place(Dec *d, const DecFed *f)
{
    int i, best = -1;
    LONG far_ = 0, limit = d->nslots - 1 - (d->one_shot ? 1 : HIST);
    if (!f->want || f->gen != d->gen) return -1;
    if (d->one_shot || d->loop_a >= 0) {
        if (f->pos < d->headpos) return -1;                      /* too late: playback got past it with frames that were still there */
        if (f->pos - d->headpos > limit) return -2;              /* also if it is still there: it could go before it is its turn */
    }
    for (i = 0; i < d->nslots; i++) if (d->slot[i].idx == f->idx) return -1;
    if (d->one_shot || d->loop_a >= 0) {
        for (i = 0; i < d->nslots; i++) {
            LONG a = d->slot[i].idx < 0 ? NEVER : ahead(d, d->slot[i].idx);
            if (a == NEVER) return i;
            if (a > limit && (best < 0 || a < far_)) { best = i; far_ = a; }      /* shown the longest time ago */
        }
        return best >= 0 ? best : -2;
    }
    for (i = 0; i < d->nslots; i++) if (d->slot[i].idx < 0) return i;
    for (i = 0; i < d->nslots; i++) {                            /* stepping: the one farthest from the frame on screen */
        LONG a = labs(d->slot[i].idx - d->head);
        if (d->slot[i].idx != d->head && a > labs(f->idx - d->head) && a > far_) { best = i; far_ = a; }
    }
    return best;
}

static DWORD WINAPI dreader(LPVOID arg)
{
    Dec *d = (Dec *)arg;
    uint8_t *scrap = (uint8_t *)malloc(d->bytes);
    while (!d->quit && scrap) {
        DecFed f;
        int s, ok;
        void *view = NULL, *p = scrap;
        if (d->ft == d->fh) {
            if (d->one_shot && WaitForSingleObject(d->t_feed, 0) == WAIT_OBJECT_0 && d->ft == d->fh) break;
            Sleep(1);
            continue;
        }
        BARRIER();
        f = d->fed[(unsigned)d->ft % DEC_FED];
        for (;;) {
            EnterCriticalSection(&d->cs);
            s = place(d, &f);
            if (s >= 0) d->slot[s].idx = -1;
            LeaveCriticalSection(&d->cs);
            if (s != -2 || d->quit) break;
            Sleep(1);
        }
        if (d->quit) break;
        if (s >= 0 && !(p = sect_map(&d->mem, (uint64_t)s * d->bytes, d->bytes, 1, &view))) { p = scrap; s = -1; }
        ok = read_all(d->out_r, p, d->bytes);
        if (view) UnmapViewOfFile(view);
        if (!ok) break;
        EnterCriticalSection(&d->cs);
        if (s >= 0) { d->slot[s].idx = f.idx; }
        LeaveCriticalSection(&d->cs);
        InterlockedIncrement(&d->ft);
    }
    d->eof = 1;
    free(scrap);
    return 0;
}

int dec_open(Dec *d, int w, int h, int slots, int one_shot)
{
    char exe[MAX_PATH], cmd[1200];
    int i;
    memset(d, 0, sizeof *d);
    d->w = w; d->h = h; d->bytes = (size_t)w * (size_t)h * 3u / 2u; d->nslots = slots; d->one_shot = one_shot;
    d->cur = d->head = d->loop_a = -1;
    for (i = 0; i < DEC_SLOTS; i++) d->slot[i].idx = -1;
    if (!sect_open(&d->mem, (uint64_t)d->bytes * (uint64_t)slots)) return 0;
    ffmpeg_path(exe, sizeof exe);
    /* interactive: one thread, a frame comes out 2 frames after it went in (without the small probesize: 20 later; with -fflags nobuffer
     * the first 22 would be lost). Export: 4 threads. */
    snprintf(cmd, sizeof cmd, "\"%s\" -hide_banner -loglevel error -nostats -probesize 32 -analyzeduration 0 -filter_threads 1 %s -f h264 -framerate %d "
             "-i pipe:0 -fps_mode passthrough -flush_packets 1 -f rawvideo -pix_fmt nv12 pipe:1", exe, one_shot ? "-threads 4" : "-threads 1 -flags low_delay", g_mode->fps);
    if (!spawn(cmd, NULL, one_shot ? "ffmpeg_export_dec_log.txt" : "ffmpeg_play_log.txt", &d->in_w, 1u << 16, &d->out_r, (DWORD)d->bytes, NORMAL_PRIORITY_CLASS, &d->proc)) { sect_close(&d->mem); return 0; }
    InitializeCriticalSection(&d->cs);
    if (one_shot) return 1;                                      /* threads start with the first seek */
    d->t_feed = CreateThread(NULL, 0, feeder, d, 0, NULL);
    d->t_read = CreateThread(NULL, 0, dreader, d, 0, NULL);
    return 1;
}

void dec_close(Dec *d)
{
    if (!d->proc) return;
    InterlockedExchange(&d->quit, 1);
    TerminateProcess(d->proc, 0);                                /* unblocks both pipes */
    if (d->t_feed) WaitForSingleObject(d->t_feed, INFINITE);
    if (d->t_read) WaitForSingleObject(d->t_read, INFINITE);
    close_h(&d->t_feed); close_h(&d->t_read); close_h(&d->in_w); close_h(&d->out_r); close_h(&d->proc);
    sect_close(&d->mem);
    DeleteCriticalSection(&d->cs);
}

/* frames [from, end), then again from loop_a (loop_a < 0: stop) */
void dec_seek(Dec *d, LONG from, LONG end, LONG loop_a)
{
    EnterCriticalSection(&d->cs);
    d->gen++;
    d->from = from; d->end = end; d->loop_a = loop_a;
    d->lap = 0;
    if (d->one_shot || loop_a >= 0) { d->head = from; d->headpos = loop_a >= 0 ? from - loop_a : from; }
    d->cur = key_before(from);
    LeaveCriticalSection(&d->cs);
    if (d->one_shot && !d->t_feed) {
        d->t_feed = CreateThread(NULL, 0, feeder, d, 0, NULL);
        d->t_read = CreateThread(NULL, 0, dreader, d, 0, NULL);
    }
}

/* a jump to one frame while paused: from here on the frames around it are kept, not those around the picture on screen */
void dec_goto(Dec *d, LONG f)
{
    EnterCriticalSection(&d->cs);
    d->head = f;
    LeaveCriticalSection(&d->cs);
    dec_seek(d, f, f + 1, -1);
}

/* nothing that was asked for is still on its way */
int dec_idle(Dec *d) { return d->cur < 0 && d->fh - d->ft <= TAIL; }

int dec_has(Dec *d, LONG idx)
{
    int i, r = 0;
    EnterCriticalSection(&d->cs);
    for (i = 0; i < d->nslots; i++) if (d->slot[i].idx == idx) r = 1;
    LeaveCriticalSection(&d->cs);
    return r;
}

static int upload(Dec *d, LONG idx, GLuint tex, int show)
{
    int i, s = -1;
    void *view, *p;
    EnterCriticalSection(&d->cs);
    for (i = 0; i < d->nslots; i++) if (d->slot[i].idx == idx) s = i;
    if (s >= 0 && show == 2) { d->headpos += idx - d->head; d->head = idx; }      /* a step back is not a whole loop ahead */
    if (s >= 0 && show == 1) { LONG a = ahead(d, idx); if (a != NEVER) d->headpos += a; d->head = idx; }                                   /* from here on the reader leaves this slot alone */
    LeaveCriticalSection(&d->cs);
    if (s < 0 || !(p = sect_map(&d->mem, (uint64_t)s * d->bytes, d->bytes, 0, &view))) return 0;
    glBindTexture(GL_TEXTURE_2D, tex);
    gpu_upload(d->w, d->h * 3 / 2, p);
    UnmapViewOfFile(view);
    return 1;
}
int dec_upload(Dec *d, LONG idx, GLuint tex) { return upload(d, idx, tex, 1); }
int dec_step(Dec *d, LONG idx, GLuint tex) { return upload(d, idx, tex, 2); }
int dec_peek(Dec *d, LONG idx, GLuint tex) { return upload(d, idx, tex, 0); }
