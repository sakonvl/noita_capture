/* tracks.c - the sound of the replay: on the clock of the video, split into projectiles, enemies, environment and music.
 *
 * The video has one frame per game tick, so when the game crawls, the replay is shorter than the scene took. The sound follows: every
 * sound is recorded for itself and put where the tick is that started it, at its normal speed. 20 explosions in a second of play are
 * 20 explosions in a second of replay, even if the game needed ten seconds for them.
 *
 * Sorting. All effects play through bus:/game_sfx. In it sit groups of ours: one per kind, in each of them "slots". A sound is moved
 * into a slot when it starts (on FMOD Studio's update thread, before it is heard); all sounds of a slot have the same distance between
 * the mixer's clock and the video's. At full speed that is one slot per kind. What has no end of its own (loops, ambience, music) goes
 * to a "bed": it follows the video's clock by leaving something out now and then, with a crossfade.
 *
 * Noita lets only a few sounds of a kind play and stops the oldest. While the game is slow, such a sound is not stopped but muted: the
 * game sounds as always, the replay has it to its end.
 *
 * Level. game_sfx itself is turned down to 0; its sound leaves through EQ, compressor, two sends (one mixer block each), a volume and a
 * master chain with low-pass, 18 dB of gain, compressor and limiter. The EQ and the low-pass are done here again (measured: equal to
 * 0.01 dB), the gain of the compressors and the limiter is measured and applied.
 *
 * The main track is the game's own mix as long as the game keeps up, otherwise the sum of all the parts. */
#include "nc.h"
#define MAXN  1024                                               /* frames in a mixer block, at most */
#define SUB   64                                                 /* gains are measured this often */
#define PEND  1024
#define NSLOT 128
#define MAXINST 80                                               /* sounds of one kind that may play at once, with those kept for the replay */
#define ACC   (1u << 19)                                         /* 10.9 s: how far a sound can reach beyond the tick that started it */
#define BED   (1u << 17)
#define CLOSE 1024                                               /* sounds this close together (21 ms) share a slot */
#define SLACK 1920                                               /* 40 ms: how far a bed may be off before it is moved */
#define FADE  1024
#define TRAIL 6000                                               /* the newest 125 ms can still change */

const char *const g_tr_name[TR_N] = { "Main", "Projectiles", "Enemies", "Environment", "Music" };
enum { C_PROJ, C_ENEMY, C_ENV, C_OTHER, C_N };                   /* other: the player's own sounds and the like, in the main track only */
enum { T_SFX_IN, T_SFX_PRE, T_SFX_POST, T_AMB_PRE, T_AMB_POST, T_MST_PRE, T_MUSIC, T_INTRO, T_MREV, T_UI, T_CAT, T_BED = T_CAT + C_N, T_SLOT = T_BED + C_N, T_N = T_SLOT + NSLOT };
enum { D_SFX, D_AMB = D_SFX + C_N, D_MUSIC, D_UI, D_MAIN, D_N };       /* beds */
enum { B_MASTER, B_SFX, B_AMB, B_OUT, B_REV, B_MUSIC, B_INTRO, B_MREV, B_UI, B_N };
static const char *const bus_path[B_N] = { "bus:/", "bus:/game_sfx", "bus:/ambient", "bus:/ambience+reverb", "bus:/reverb", "bus:/music", "bus:/music_intro_etc", "bus:/music_reverb", "bus:/Ui" };
enum { DT_COMP = 18, DT_LOWPASS = 20, DT_SEND = 24, DT_EQ = 36 };

typedef int (__stdcall *F1)(void *);
typedef int (__stdcall *F2)(void *, void *);
typedef int (__stdcall *F3)(void *, void *, void *);
typedef int (__stdcall *FList)(void *, void **, int, int *);
static struct {
    F2 BusGroup, InstGroup, InstDesc, GetID, Parent, Volume, NumDSP, NumGroups, Type, OneShot; F1 BusLock;
    F3 GetBus, NewGroup; FList Banks, Events, Insts;
    int (__stdcall *Path)(void *, char *, int, int *);
    int (__stdcall *AddGroup)(void *, void *, int, void **), (__stdcall *AddDSP)(void *, int, void *), (__stdcall *GetDSP)(void *, int, void **);
    int (__stdcall *GetF)(void *, int, float *, char *, int), (__stdcall *GetI)(void *, int, int *, char *, int);
    F2 Virtual, Sound, Mode; int (__stdcall *Channel)(void *, int, void **), (__stdcall *Format)(void *, int *, int *, int *, int *);
    int (__stdcall *SetCallback)(void *, void *, unsigned), (__stdcall *Property)(void *, const char *, void *), (__stdcall *EventByID)(void *, const void *, void **);
} fm;

static int state;                                                /* 0 not begun, 1 waiting for the buses, 2 being set up, 3 running, -1 not possible */
static volatile LONG routing, enabled = 1, built;                /* routing: 3 = to be set up, 2 = just set up, 1 = running; built: the step that failed */
static void *studio, *core, *bus[B_N], *grp[B_N], *cat[C_N], *bedg[C_N], *dsp[T_N];
static int16_t *ring[TR_N];
void *g_real_event_start, *g_real_event_stop;

/* ------------------------------------------------------------------ clocks (32-bit frame counters, may wrap) */
static volatile LONG tick_pos, tick_off;                         /* sound position of the newest tick; that minus the mixer's clock */
static volatile LONG real_now;                                   /* the mixer's clock */
static volatile LONG slow, healthy = 1;                          /* the game is clearly / not at all too slow */

void audio_tick(uint32_t pos)                                    /* game thread, for every tick that is part of the video */
{
    static double t0, avg = 1.0 / 60.0;
    double t = now_sec(), d = CLAMP(t - t0, 0.0, 0.25);
    if (t - t0 > 0.5) d = avg;                                   /* the replay was open, or a loading screen */
    t0 = t;
    avg += (d - avg) * (d > avg ? 0.3 : 0.08);
    slow = avg > 1.0 / 50.0; healthy = avg < 1.0 / 58.0;
    tick_pos = (LONG)pos;
    tick_off = (LONG)(pos - (uint32_t)real_now);
}

/* ------------------------------------------------------------------ mixer thread */
typedef struct { void *g; volatile LONG off; volatile int cat, ghost, used; float live, level; void *inst; double t;      /* level: how loud a kept sound still is; t: last time it was seen in use */ uint32_t from, to; int heard; double e; } Slot;
static Slot slot[NSLOT];
typedef struct { float (*b)[2]; LONG off; uint32_t end; int open, fade, cap; } Bed;
static Bed bed[D_N];
static float (*acc[C_N])[2];
static float tb[T_CAT][MAXN * 2], t_cats[MAXN * 2];
static uint8_t filled[T_CAT], bed_used[D_N];
static volatile float lv_sfx, lv_amb, lv_mus;                    /* volumes on the way out, read on the game thread */
static float g_sfx = 1, g_amb = 1, g_mst = 1, o_sfx = 1, o_amb = 1, o_mst = 1;       /* gains now and one block earlier */
static volatile LONG leak, slots_synced = 1, busy;
static LONG off_now;                                             /* the beds' clock: tick_off without its jitter */
static int synced, begun;
static uint32_t fin, real_from;                                  /* everything before fin is finished; real_from: since when the game's own mix fits */
static double e_all, e_leak;
static unsigned n_jump, n_late;

void mix_stereo(const float *in, float *out, unsigned n, int ch)
{
    static const float k = 0.7071f;
    unsigned i;
    if (ch == 2) { memcpy(out, in, (size_t)n * 8u); return; }
    for (i = 0; i < n; i++) {
        const float *f = in + (size_t)i * (size_t)ch;
        float l = f[0], r = ch > 1 ? f[1] : f[0];
        if (ch == 4) { l += k * f[2]; r += k * f[3]; }
        if (ch >= 6) { l += k * (f[2] + f[4]); r += k * (f[2] + f[5]); }
        if (ch == 8) { l += k * f[6]; r += k * f[7]; }
        out[i * 2] = l; out[i * 2 + 1] = r;
    }
}

#ifdef NC_DUMP                                                   /* test/ingame/nukes.py: where every single sound went */
static void dump_slot(int i)
{
    if (slot[i].heard) nlog("SLOT %d kind %d%s: %u - %u, energy %.1f", i, slot[i].cat, slot[i].ghost ? " kept" : "", slot[i].from, slot[i].to, slot[i].e);
    slot[i].heard = 0; slot[i].e = 0;
}
#define DUMP_SLOT(i) dump_slot(i)
#define DUMP_SORT(i, s) dump_sort(i, s)
#else
#define DUMP_SLOT(i) (void)0
#define DUMP_SORT(i, s) (void)0
#endif

static void bed_write(Bed *b, const float *x, unsigned n, uint32_t delay, float g0, float g1)
{
    const LONG want = off_now;
    const uint32_t at = (uint32_t)real_now + delay;
    LONG ahead = b->off - want;
    uint32_t p;
    unsigned i;
    if (b->open && ahead > b->cap) b->open = 0;                  /* too far ahead of the video: leave some out */
    if (!b->open) {
        LONG left = (LONG)(b->end - (at + (uint32_t)want));
        if (left > b->cap / 2) return;
        b->off = left > FADE ? (LONG)(b->end - FADE - at) : want;
        b->open = 1; b->fade = FADE; n_jump++;
    } else if ((ahead > SLACK && healthy) || ahead < -SLACK) { b->off = want; b->fade = FADE; n_jump++; }
    p = at + (uint32_t)b->off;
    if (p + n - fin > BED - 4096u) { if ((LONG)(p - fin) < 0) n_late++; return; }
    for (i = 0; i < n; i++, p++) if ((LONG)(p - fin) >= 0) {
        float *d = b->b[p & (BED - 1)], g = g0 + (g1 - g0) * (float)i / (float)n, t = 1.0f;
        if (b->fade > 0) t = 1.0f - (float)b->fade-- / FADE;
        d[0] += (x[i * 2] * g - d[0]) * t; d[1] += (x[i * 2 + 1] * g - d[1]) * t;
    }
    b->end = p;
}

static int __stdcall tap(void **st, float *in, float *out, unsigned n, int ch, int *outch)
{
    static float x[MAXN * 2];
    void *self = st[0];                                          /* FMOD_DSP_STATE: its first member is the DSP */
    int k;
    unsigned i;
    if (outch) *outch = ch;
    if (!in) { memset(out, 0, (size_t)n * (size_t)ch * 4u); return 0; }
    if (out != in) memcpy(out, in, (size_t)n * (size_t)ch * 4u);
    for (k = 0; k < T_N && dsp[k] != self; k++) {}
    if (k == T_N || n > MAXN || ch < 1) return 0;
    if (k >= T_SLOT) {
        Slot *s = &slot[k - T_SLOT];
        if (aud_on && begun && s->used) {                        /* an empty slot has nothing to add, and its position is an old one */
            const float g0 = o_sfx * o_mst * lv_sfx, g1 = g_sfx * g_mst * lv_sfx;
            uint32_t p = (uint32_t)real_now + 2u * n + (uint32_t)s->off;
            mix_stereo(in, x, n, ch);
            if (p + n - fin > ACC - 4096u) n_late++;
            else for (i = 0; i < n; i++, p++) if ((LONG)(p - fin) >= 0) {
                float *d = acc[s->cat][p & (ACC - 1)], g = g0 + (g1 - g0) * (float)i / (float)n;
                d[0] += x[i * 2] * g; d[1] += x[i * 2 + 1] * g;
            }
#ifdef NC_DUMP
            for (i = 0; i < n * 2; i++) if (fabsf(x[i]) > 1e-3f) { if (!s->heard) s->from = (uint32_t)real_now + 2u * n + (uint32_t)s->off; s->heard = 1; s->to = (uint32_t)real_now + 2u * n + (uint32_t)s->off; s->e += x[i] * x[i]; }
#endif
        }
        if (s->ghost) {
            float p = 0;
            for (i = 0; i < n * (unsigned)ch; i++) p = fmaxf(p, fabsf(in[i]));
            s->level = fmaxf(p, s->level * 0.93f);
        }
        if (s->ghost) for (i = 0; i < n; i++) {                  /* the game wanted it stopped: fade it out there, in 100 ms */
            int c;
            for (c = 0; c < ch; c++) out[i * (unsigned)ch + (unsigned)c] *= s->live;
            s->live = s->live > 0.0f ? s->live - 1.0f / 4800.0f : 0.0f;
        }
        return 0;
    }
    if (!aud_on) return 0;
    if (k >= T_BED) {
        if (begun) { mix_stereo(in, x, n, ch); bed_write(&bed[D_SFX + k - T_BED], x, n, 2u * n, o_sfx * o_mst * lv_sfx, g_sfx * g_mst * lv_sfx); bed_used[D_SFX + k - T_BED] = 1; }
    } else if (k >= T_CAT) { mix_stereo(in, x, n, ch); for (i = 0; i < n * 2; i++) t_cats[i] += x[i]; }
    else { mix_stereo(in, tb[k], n, ch); filled[k] = 1; }
    return 0;
}

static float ratio(const float *post, const float *pre, float old)       /* the gain between two points of the mix */
{
    float a = 0, b = 0;
    int i;
    for (i = 0; i < SUB * 2; i++) { a += post[i] * pre[i]; b += pre[i] * pre[i]; }
    return b > 1e-10f ? CLAMP(a / b, 0.0f, 40.0f) : old;
}

/* ---- the finished part: EQ, low-pass, limiter */
typedef struct { float b0, b1, b2, a1, a2; int on; } Biquad;
static struct { Biquad q[5]; float lp; } coef = { .lp = 1.0f };  /* written by the game thread, a torn read lasts one block */
static float z_eq[C_N][5][2][2], z_lp[C_N + 3][2][2];
typedef struct { float hold[SUB * 2], g; } Lim;
static Lim lim[TR_N];
static float w_real;

static void lim_write(int t, float *x, uint32_t pos)             /* peaks above full scale (many explosions at once) are turned down smoothly; SUB frames of delay */
{
    Lim *l = &lim[t];
    float ph = 0, pn = 0, g1;
    int i;
    int16_t *d = ring[t] + (size_t)((pos - SUB) & (AUD_RING - 1)) * 2u;
    for (i = 0; i < SUB * 2; i++) { ph = fmaxf(ph, fabsf(l->hold[i])); pn = fmaxf(pn, fabsf(x[i])); }
    ph = fmaxf(ph, pn);
    g1 = fminf(l->g + (1.0f - l->g) * 0.013f, ph > 0.98f ? 0.98f / ph : 1.0f);
    for (i = 0; i < SUB * 2; i++) {
        float v = l->hold[i] * (l->g + (g1 - l->g) * (float)(i / 2) / SUB) * 32767.0f;
        d[i] = (int16_t)CLAMP(lrintf(v), -32768L, 32767L);
    }
    l->g = g1;
    memcpy(l->hold, x, sizeof l->hold);
}
static void lowpass(int k, float *x)
{
    int i, c;
    for (c = 0; c < 2; c++) {
        float a = z_lp[k][c][0], b = z_lp[k][c][1];
        for (i = c; i < SUB * 2; i += 2) { a += (x[i] - a) * coef.lp; b += (a - b) * coef.lp; x[i] = b; }
        z_lp[k][c][0] = fabsf(a) < 1e-15f ? 0 : a; z_lp[k][c][1] = fabsf(b) < 1e-15f ? 0 : b;
    }
}
static void equalize(int k, float *x)
{
    int i, c, q;
    for (q = 0; q < 5; q++) {
        const Biquad f = coef.q[q];
        if (f.on) for (c = 0; c < 2; c++) {
            float a = z_eq[k][q][c][0], b = z_eq[k][q][c][1];
            for (i = c; i < SUB * 2; i += 2) { float v = x[i], y = f.b0 * v + a; a = f.b1 * v - f.a1 * y + b; b = f.b2 * v - f.a2 * y; x[i] = y; }
            z_eq[k][q][c][0] = fabsf(a) < 1e-15f ? 0 : a; z_eq[k][q][c][1] = fabsf(b) < 1e-15f ? 0 : b;
        }
    }
}
static void take(float *x, float (*b)[2], uint32_t mask, uint32_t pos)
{
    float *s = b[pos & mask];                                    /* pos is a multiple of SUB */
    int i;
    for (i = 0; i < SUB * 2; i++) x[i] += s[i];
    memset(s, 0, SUB * 8);
}
static void finish(uint32_t to)
{
    while ((LONG)(to - fin) >= SUB) {
        float s[C_N + 3][SUB * 2], m[SUB * 2] = { 0 }, r[SUB * 2] = { 0 };
        const int split = routing != 0, real = !split || (synced && (LONG)(fin - real_from) >= 0);
        int k, i;
        memset(s, 0, sizeof s);
        for (k = 0; k < C_N; k++) { take(s[k], acc[k], ACC - 1, fin); take(s[k], bed[D_SFX + k].b, BED - 1, fin); equalize(k, s[k]); }
        for (k = 0; k < 3; k++) take(s[C_N + k], bed[D_AMB + k].b, BED - 1, fin);
        take(r, bed[D_MAIN].b, BED - 1, fin);
        for (k = 0; k < C_N + 3; k++) { lowpass(k, s[k]); for (i = 0; i < SUB * 2; i++) m[i] += s[k][i]; }
#ifdef NC_DUMP                                                   /* test/ingame/tracks.py, routing.py: the game's own mix, the sum of the parts, the four parts */
        {
            static FILE *f;
            if (!f) { char p[MAX_PATH]; snprintf(p, sizeof p, "%.240s\\tracks.f32", g_out); f = fopen(p, "wb"); nlog("audio: tracks from %u, video at %u", (unsigned)fin, (unsigned)tick_pos); }
            if (f) { float e[SUB * 2]; for (i = 0; i < SUB * 2; i++) e[i] = s[C_ENV][i] + s[C_N][i]; fwrite(r, sizeof r, 1, f); fwrite(m, sizeof m, 1, f); fwrite(s[C_PROJ], sizeof e, 1, f); fwrite(s[C_ENEMY], sizeof e, 1, f); fwrite(e, sizeof e, 1, f); fwrite(s[C_N + 1], sizeof e, 1, f); }
        }
#endif
        for (i = 0; i < SUB; i++) {
            w_real = real ? fminf(w_real + 1.0f / FADE, 1.0f) : fmaxf(w_real - 1.0f / FADE, 0.0f);
            for (k = 0; k < 2; k++) { m[i * 2 + k] += (r[i * 2 + k] - m[i * 2 + k]) * w_real; s[C_ENV][i * 2 + k] += s[C_N][i * 2 + k]; }
        }
        lim_write(TR_MAIN, m, fin); lim_write(TR_PROJ, s[C_PROJ], fin); lim_write(TR_ENEMY, s[C_ENEMY], fin); lim_write(TR_ENV, s[C_ENV], fin); lim_write(TR_MUSIC, s[C_N + 1], fin);
        fin += SUB;
    }
}

void tracks_block(const float *mix, unsigned n, int ch)          /* once per block, after everything else in the graph has run */
{
    static float m[MAXN * 2], mus[MAXN * 2];
    LONG off = tick_off;
    unsigned i, x;
    int k;
    if (!ring[TR_MAIN] || n > MAXN) { real_now += (LONG)n; return; }
    InterlockedExchange(&busy, 1);
    if (!aud_on) { busy = 0; return; }                           /* audio_flush is at work */
    if (!begun) { begun = 1; fin = ((uint32_t)tick_pos - TRAIL) & ~(uint32_t)(SUB - 1); off_now = off; for (k = 0; k < D_N; k++) { bed[k].off = off; bed[k].end = fin; bed[k].open = 1; } }
    if (off - off_now > SLACK || off - off_now < -SLACK) off_now = off;
    mix_stereo(mix, m, n, ch);
    if (routing) {
        for (k = 0; k < T_CAT; k++) if (!filled[k]) memset(tb[k], 0, (size_t)n * 8u);
        for (i = 0; i < n * 2; i++) {
            float d = tb[T_SFX_IN][i] - t_cats[i];
            e_all += tb[T_SFX_IN][i] * tb[T_SFX_IN][i]; e_leak += d * d;
            if (d > 1e-4f || d < -1e-4f) leak = 1;
            mus[i] = tb[T_MUSIC][i] + tb[T_INTRO][i] + tb[T_MREV][i];
        }
        bed_write(&bed[D_AMB], tb[T_AMB_PRE], n, n, o_amb * o_mst * lv_amb, g_amb * g_mst * lv_amb);
        bed_write(&bed[D_MUSIC], mus, n, 0, o_mst * lv_mus, g_mst * lv_mus);
        bed_write(&bed[D_UI], tb[T_UI], n, 0, o_mst * lv_mus, g_mst * lv_mus);
        for (k = 0; k < C_N; k++) if (!bed_used[k]) { static const float none[MAXN * 2]; bed_write(&bed[D_SFX + k], none, n, 2u * n, 0, 0); }
        o_sfx = g_sfx; o_amb = g_amb; o_mst = g_mst;
        for (x = 0; x + SUB <= n; x += SUB) {
            g_sfx = ratio(tb[T_SFX_POST] + x * 2, tb[T_SFX_PRE] + x * 2, g_sfx);
            g_amb = ratio(tb[T_AMB_POST] + x * 2, tb[T_AMB_PRE] + x * 2, g_amb);
            g_mst = ratio(m + x * 2, tb[T_MST_PRE] + x * 2, g_mst);
        }
        /* the game's own mix: usable while every sound in it has the same distance to the video's clock */
        k = slots_synced && bed[D_SFX].off == off_now && bed[D_SFX + 1].off == off_now && bed[D_SFX + 2].off == off_now && bed[D_MUSIC].off == off_now && bed[D_AMB].off == off_now;
        if (k && !synced) { bed[D_MAIN].off = off_now; bed[D_MAIN].open = 1; bed[D_MAIN].fade = 0; real_from = (uint32_t)(real_now + off_now); }
        synced = k;
        if (synced) bed_write(&bed[D_MAIN], m, n, 0, 1, 1);
    } else bed_write(&bed[D_MAIN], m, n, 0, 1, 1);
    memset(filled, 0, sizeof filled); memset(bed_used, 0, sizeof bed_used); memset(t_cats, 0, sizeof t_cats);
    real_now += (LONG)n;
    finish((uint32_t)tick_pos - TRAIL);
    busy = 0;
}
int tracks_alloc(void)
{
    static const int cap[D_N] = { 14400, 14400, 14400, 14400, 48000, 96000, 14400, 14400 };      /* how far each bed may run ahead: loops 0.3 s, ambience 1 s, music 2 s */
    int k;
    if (ring[TR_MAIN]) return 1;
    for (k = 0; k < C_N; k++) if (!acc[k] && !(acc[k] = (float (*)[2])calloc(ACC, 8u))) return 0;
    for (k = 0; k < D_N; k++) { bed[k].cap = cap[k]; if (!bed[k].b && !(bed[k].b = (float (*)[2])calloc(BED, 8u))) return 0; }
    for (k = 0; k < TR_N; k++) lim[k].g = 1.0f;
    for (k = TR_N - 1; k >= 0; k--) if (!ring[k] && !(ring[k] = (int16_t *)calloc(AUD_RING, 4u))) return 0;
    return 1;
}
uint32_t audio_final(void) { return fin - SUB; }                 /* the sound before this position does not change any more */
void audio_flush(void)                                           /* recording is held (aud_on is 0): finish everything up to the newest tick */
{
    int i;
    for (i = 0; i < 50 && busy; i++) Sleep(1);
    for (i = 0; i < NSLOT; i++) DUMP_SLOT(i);
    if (ring[TR_MAIN] && begun) finish(((uint32_t)tick_pos + SUB * 14u) & ~(uint32_t)(SUB - 1));
}
void audio_read(int track, uint32_t pos, int16_t *dst, int frames)
{
    const int16_t *from = ring[track];
    const uint32_t end = audio_final();
    int i;
    for (i = 0; i < frames; i++) {
        uint32_t back = end - (pos + (uint32_t)i);               /* 1 .. AUD_RING - margin: still in the ring */
        const int16_t *s = from + (size_t)((pos + (uint32_t)i) & (AUD_RING - 1)) * 2u;
        int ok = from && back - 1u < AUD_RING - 8192u;
        dst[i * 2] = ok ? s[0] : 0; dst[i * 2 + 1] = ok ? s[1] : 0;
    }
}

/* ------------------------------------------------------------------ sorting: hooks on EventInstance::start and ::stop, FMOD's update thread */
static int max_voices = 20;                                      /* FMOD decodes 32 compressed sounds at once (more after more_decoders) and drops what comes on top */
typedef struct { void *volatile inst; uint32_t pos, real; int mute; } Fresh;     /* pos: where the tick it belongs to starts */
static Fresh fresh[PEND];                                        /* game thread -> update thread */
static volatile LONG fresh_n;
static struct { void *inst; int c, once, mute; uint32_t pos, real; double t; } pend[PEND];
static int npend;
static volatile LONG voices, voices_seq;                         /* sounds being decoded now */
static void *muted[64]; static volatile int n_muted;                      /* game thread: sounds that play on for the recording only */
static unsigned n_sorted, n_sweep, n_full, n_kept;
static LONG full_off;
static int n_room;
static unsigned n_given;
static double cb_max;
static double cb_sum; static unsigned cb_n;

static int classify(const char *p)
{
    if (!strncmp(p, "event:/", 7)) p += 7;
#define PFX(s) (!strncmp(p, s, sizeof(s) - 1))
    if (PFX("projectiles") || PFX("player_projectiles") || PFX("explosion")) return C_PROJ;
    if (PFX("animals")) return C_ENEMY;
    if (PFX("player/") || PFX("items") || PFX("ui") || PFX("music")) return C_OTHER;
    return C_ENV;
}
static void tell(void *inst, int mute)
{
    static volatile LONG lock;
    LONG i;
    while (InterlockedExchange(&lock, 1)) Sleep(0);
    i = fresh_n;
    fresh[i & (PEND - 1)].pos = (uint32_t)tick_pos + (uint32_t)aud_rate / 60u;      /* the tick that is being worked out */
    fresh[i & (PEND - 1)].real = (uint32_t)real_now;
    fresh[i & (PEND - 1)].mute = mute;
    fresh[i & (PEND - 1)].inst = inst;
    InterlockedIncrement(&fresh_n);
    lock = 0;
}
/* FMOD has a limit of its own for every event (10 for most explosions) and does not start another one beyond it; sounds that are kept for
 * the replay count. The events Noita itself limits (to 5 or less) get more room, so the live game does not change. FMOD has no function
 * for this: it is a field of the loaded event, only written if everything around it is as expected in FMOD 2.1.5. */
static int peek(const void *a, void *out, size_t n) { SIZE_T g = 0; return ReadProcessMemory(GetCurrentProcess(), a, out, n, &g) && g == n; }
static int raise_limit(void *d)                                  /* 1: raised, -1: another FMOD */
{
    static const uint8_t code[] = { 0x55, 0x8B, 0xEC, 0x8B, 0x4D, 0x08, 0x0F, 0xB6, 0xC1, 0x8B, 0x14, 0x85 };     /* handle -> object */
    uint8_t c[16];
    uint32_t h = (uint32_t)(uintptr_t)d, tab, page, obj, o[3], id[4], id2[4], lim;
    if (fm.GetID(d, id)) return 0;
    if (!peek((char *)GetModuleHandleA("fmodstudio.dll") + 0x9C550, c, sizeof c) || memcmp(c, code, sizeof code)) return -1;
    memcpy(&tab, c + 12, 4);
    if (!peek((void *)(uintptr_t)(tab + (h & 255u) * 4u), &page, 4) || !page || !peek((void *)(uintptr_t)(page + ((h >> 8) & 0x1FFFu) * 4u), &obj, 4) || (obj & 1u)
        || !peek((void *)(uintptr_t)obj, o, sizeof o) || o[0] != h || !peek((void *)(uintptr_t)(o[2] + 0x0Cu), id2, 16) || memcmp(id, id2, 16)
        || !peek((void *)(uintptr_t)(o[2] + 0xA8u), &lim, 4) || lim < 1 || lim >= MAXINST) return 0;
    *(volatile uint32_t *)(uintptr_t)(o[2] + 0xA8u) = MAXINST;
    n_room++;
    return 1;
}
static void more_room(void *inst)
{
    static const uint32_t inner[][4] = {                         /* explosions are built from these events, which have limits of their own (10 and 15) */
        { 0x74086216, 0x456170B3, 0x81A0C285, 0xC3E064BD },
        { 0x1A4CED18, 0x47A31AA4, 0x104CC394, 0xBAED2AFD },
        { 0xCAF5D636, 0x4E22756A, 0x2D889299, 0x8169AE17 },
        { 0x67B24886, 0x48C48B94, 0x22ACB1A1, 0x2705C6D9 },
        { 0x415FFB8F, 0x453C74AA, 0x9C82FDA6, 0x43BC3D3E },
        { 0x3930BDA2, 0x44B62042, 0xF58A8191, 0xAE9CCECF },
        { 0x75AFDBE2, 0x4EE0EFC4, 0x584A4DB3, 0xAD42F8F9 },
    };
    static void *seen[1024];
    static int bad, inner_done;
    struct { const char *name; int type; float v; int pad[4]; } u;
    uint32_t h;
    void *d = NULL;
    int once = 0, i;
    if (bad || fm.InstDesc(inst, &d) || !d) return;
    h = (uint32_t)(uintptr_t)d;
    if (seen[(h >> 8) & 1023] == d) return;
    seen[(h >> 8) & 1023] = d;
    if (fm.OneShot(d, &once) || !once || fm.Property(d, "stealing_policy_custom", &u)) return;
    if (raise_limit(d) < 0) { bad = 1; nlog("tracks: another FMOD version, its limits stay"); return; }
    if (!inner_done) {
        inner_done = !fm.EventByID(studio, inner[0], &d);         /* their bank may not be loaded yet: again at the next new event */
        for (i = 0; inner_done && i < (int)(sizeof inner / sizeof inner[0]); i++) {
            int e = fm.EventByID(studio, inner[i], &d), ok = e ? 0 : raise_limit(d);
            if (ok != 1) nlog("tracks: inner explosion sound %d keeps its limit (%d, %d)", i, e, ok);
        }
    }
}
/* FMOD makes its Vorbis decoders in one go at the start: 32, too few for a pile of explosions. Its own function makes a bigger set here.
   The old set stays: sounds that are playing hand their decoder back to it. Only for the exact FMOD that Noita comes with. */
static void more_decoders(void)
{
    enum { POOLS = 0x10980, VORBIS = 5, COUNT = 128 };
    static const uint8_t make_code[] = { 0x55, 0x8B, 0xEC, 0x53, 0x8B, 0x5D, 0x08, 0x56, 0x57, 0x8B, 0xF9, 0x83, 0xBC, 0x9F, 0x80, 0x09, 0x01, 0x00, 0x00, 0x75, 0x4E };
    typedef int (__thiscall *PFN_Make)(void *, int, void *, int, int);
    typedef void *(__cdecl *PFN_Desc)(void);
    char *m = (char *)GetModuleHandleA("fmod.dll"), *sys = (char *)core;
    uint8_t c[32], d[128];
    uint32_t old, pool[5], now, desc;
    double t = now_sec();
    int e;
    if (max_voices > 20 || !m || !sys) return;
    if (!peek(m + 0xD86B0, c, sizeof make_code) || memcmp(c, make_code, sizeof make_code) || !peek(m + 0x14CB0, d, 126) || d[0] != 0xC7 || d[1] != 0x05 || d[10] != 0xB8 || d[125] != 0xC3
        || memcmp(d + 2, d + 11, 4) || d[101] != VORBIS
        || !peek(sys + POOLS + VORBIS * 4, &old, 4) || !old || !peek((void *)(uintptr_t)old, pool, sizeof pool) || pool[0] != (uint32_t)(uintptr_t)sys || pool[1] != VORBIS || pool[2] < 8 || pool[2] > 256) {
        nlog("tracks: another FMOD version, its number of decoders stays");
        return;
    }
    if (pool[2] >= COUNT) { max_voices = 96; return; }
    desc = (uint32_t)(uintptr_t)((PFN_Desc)(m + 0x14CB0))();
    *(volatile uint32_t *)(sys + POOLS + VORBIS * 4) = 0;
    e = ((PFN_Make)(m + 0xD86B0))(sys, VORBIS, (void *)(uintptr_t)desc, COUNT, 2);
    now = *(volatile uint32_t *)(sys + POOLS + VORBIS * 4);
    if (e || !now) { *(volatile uint32_t *)(sys + POOLS + VORBIS * 4) = old; nlog("tracks: no more decoders (error %d)", e); return; }
    max_voices = 96;                                             /* FMOD mixes 128 sounds at most */
    nlog("tracks: %u -> %d decoders in %.1f ms", pool[2], COUNT, (now_sec() - t) * 1000.0);
}
typedef int (__stdcall *PFN_Stop)(void *, int);
static void drop_quietest(int starting)                                  /* game thread. New sounds come first: the kept ones that have nearly faded out make room */
{
    static LONG seq = -1;
    static int gone;                                             /* since the last count; one explosion takes 3 or 4 decoders */
    if (seq != voices_seq) { seq = voices_seq; gone = 0; }
    gone -= starting * 3;
    while (n_muted > 0 && voices - gone > max_voices) {
        int i, k, best = 0;
        float low = 9.0f;
        void *inst;
        for (i = 0; i < n_muted; i++) {
            float v = 2.0f;                                      /* only just kept */
            for (k = 0; k < NSLOT; k++) if (slot[k].used && slot[k].ghost && slot[k].inst == muted[i]) v = slot[k].level;
            if (v < low) { low = v; best = i; }
        }
        inst = muted[best];
        memmove(muted + best, muted + best + 1, sizeof muted[0] * (size_t)(n_muted - best - 1));
        n_muted--; n_given++;
        ((PFN_Stop)g_real_event_stop)(inst, 0);
#ifdef NC_DUMP
        nlog("GIVEN UP %p at level %.4f, %ld voices", inst, low, voices);
#endif
        gone += 3;
    }
}
int __stdcall hook_event_start(void *inst)
{
    int r, i;
    if (routing == 1) { more_room(inst); drop_quietest(1); }
    r = ((F1)g_real_event_start)(inst);
    if (routing && !r) {
        for (i = 0; i < n_muted; i++) if (muted[i] == inst) muted[i--] = muted[--n_muted];      /* the address of a sound that has ended */
#ifdef NC_DUMP
        { void *d = NULL; char p[256] = ""; int k; if (!fm.InstDesc(inst, &d) && !fm.Path(d, p, sizeof p, &k) && strstr(p, "explo")) nlog("BEGIN %p %s at %u", inst, p, (uint32_t)tick_pos + 800u); }
#endif
        tell(inst, 0);
    }
    return r;
}
int __stdcall hook_event_stop(void *inst, int mode)
{
    if (routing == 1 && aud_on && slow) {
        void *d = NULL;
        struct { const char *name; int type; float v; int pad[4]; } u;
        int once = 0, i;
        for (i = 0; i < n_muted && muted[i] != inst; i++) {}
        if (i < n_muted) muted[i] = muted[--n_muted];            /* stopped for the second time: really */
        else if (!fm.InstDesc(inst, &d) && !fm.OneShot(d, &once) && once && !fm.Property(d, "stealing_policy_custom", &u)) {
            if (n_muted == 64) { ((PFN_Stop)g_real_event_stop)(muted[0], mode); memmove(muted, muted + 1, sizeof muted - sizeof muted[0]); n_muted--; }
            muted[n_muted++] = inst;
            n_kept++;
            tell(inst, 1);
            drop_quietest(0);
            return 0;
        }
    }
    return ((PFN_Stop)g_real_event_stop)(inst, mode);
}
static void pend_add(void *inst, uint32_t pos, uint32_t real, int mute, int swept)
{
    int i;
    for (i = 0; i < npend; i++) if (pend[i].inst == inst && pend[i].mute == mute) {      /* the sweep can see a sound just before its start is reported */
        if (!swept) { pend[i].pos = pos; pend[i].real = real; }
        return;
    }
    if (npend == PEND) return;
    pend[npend].inst = inst; pend[npend].c = -1; pend[npend].pos = pos; pend[npend].real = real; pend[npend].mute = mute; pend[npend++].t = now_sec();
}

static int is_empty(int i) { int n = 1; return !fm.NumGroups(slot[i].g, &n) && !n; }
static int find_slot(int c, LONG off, int mute)
{
    const double t = now_sec();
    int i, best = -1, idle = -1, n = 0;
    LONG reach;
    for (i = 0; i < NSLOT; i++) n += slot[i].used;
    reach = n > NSLOT / 2 ? 2400 : CLOSE;                         /* slots are getting scarce: up to 50 ms off is fine */
    for (i = 0; i < NSLOT; i++) {
        LONG d = slot[i].off - off;
        if (d < 0) d = -d;
        if (!slot[i].used) { if (idle < 0 || slot[i].cat == c) idle = i; continue; }
        if (slot[i].cat != c || slot[i].ghost != mute) continue;
        if (d <= reach && !mute) return i;
        if (best < 0 || d < labs((long)(slot[best].off - off))) best = i;
    }
    if (idle < 0) { n_full++; if (best >= 0) { LONG d = labs((long)(slot[best].off - off)); if (d > full_off) full_off = d; } return best; }
    i = idle;
    if (slot[i].cat != c && fm.AddGroup(cat[c], slot[i].g, 0, NULL)) return best;
    slot[i].cat = c; slot[i].off = off; slot[i].ghost = mute; slot[i].live = 1.0f; slot[i].level = 1.0f; slot[i].inst = NULL; slot[i].t = t; slot[i].used = 1;
#ifdef NC_DUMP
    slot[i].heard = 0; slot[i].e = 0;
#endif
    return i;
}
#ifdef NC_DUMP
static void dump_sort(int i, int s)
{
    void *d = NULL; char p[256] = ""; int k;
    fm.InstDesc(pend[i].inst, &d); fm.Path(d, p, sizeof p, &k);
    if (strstr(p, "explo")) nlog("SORT %p %s -> %d%s at %u", pend[i].inst, p, s, pend[i].mute ? " kept" : "", pend[i].pos);
}
#endif
static int sort_one(int i)                                       /* 1: done with it */
{
    void *g = NULL, *own, *up = NULL;                           /* own group of the sound > a group shared by all sounds of the event > bus */
    int r = fm.InstGroup(pend[i].inst, &g), k, d, s;
    if (r == 30) return 1;                                       /* the sound no longer exists */
    if (r || !g) return now_sec() - pend[i].t > 5.0;             /* not audible yet */
    own = g;
    if (pend[i].c < 0) {
        void *desc = NULL;
        char p[256] = "";
        int once = 0;                                            /* FMOD_BOOL: four bytes */
        if (fm.InstDesc(pend[i].inst, &desc) || fm.Path(desc, p, sizeof p, &k)) return 1;
        fm.OneShot(desc, &once);
        pend[i].c = classify(p); pend[i].once = once;
    }
    for (d = 0; d < 8; d++) {
        up = NULL;
        if (fm.Parent(g, &up) || !up) return now_sec() - pend[i].t > 1.0;
        if (up == grp[B_SFX]) {
            /* it is heard from now on. At full speed everything keeps the common distance; a slow game starts sounds up to a tick late: put them back */
            const LONG e = (LONG)(pend[i].pos - pend[i].real) - off_now, wait = (LONG)((uint32_t)real_now - pend[i].real);
            LONG o = e >= -SLACK && e <= SLACK && wait < (healthy ? 2000 : 1200) ? off_now : (LONG)(pend[i].pos - (uint32_t)real_now);
            s = pend[i].once ? find_slot(pend[i].c, o, 0) : -1;
            /* 0: the sound keeps its clock. With 1, FMOD restarts it from the group's, and Studio's start and stop times no longer fit: sounds get cut */
            if (!fm.AddGroup(s < 0 ? bedg[pend[i].c] : slot[s].g, own, 0, NULL)) n_sorted++;
            DUMP_SORT(i, s);
            return 1;
        }
        for (k = 0; k < NSLOT; k++) if (up == slot[k].g) {
            if (pend[i].mute && !slot[k].ghost && (s = find_slot(slot[k].cat, slot[k].off, 1)) >= 0) { slot[s].inst = pend[i].inst; fm.AddGroup(slot[s].g, own, 0, NULL); DUMP_SORT(i, s); }
            return 1;
        }
        for (k = 0; k < C_N; k++) if (up == bedg[k]) return 1;
        g = up;
    }
    return 1;                                                    /* on another bus */
}
static void sweep(void)                                          /* everything that plays right now */
{
    static void *banks[64], *ev[4096], *in[256];
    int nb = 0, ne, ni, b, e;
    if (fm.Banks(studio, banks, 64, &nb)) return;
    for (b = 0; b < nb; b++) {
        ne = 0;
        if (fm.Events(banks[b], ev, 4096, &ne)) continue;
        for (e = 0; e < ne; e++) { ni = 0; if (!fm.Insts(ev[e], in, 256, &ni)) while (ni-- > 0) pend_add(in[ni], (uint32_t)(real_now + off_now), (uint32_t)real_now, 0, 1); }
    }
    n_sweep++;
}
static int find(void *g, int type, void **d)                     /* index in the group, -1 */
{
    int n = 0, i, t;
    fm.NumDSP(g, &n);
    for (i = 0; i < n; i++) if (!fm.GetDSP(g, i, d) && !fm.Type(*d, &t) && t == type) return i;
    *d = NULL;
    return -1;
}
static int add_tap(void *g, int idx, int k)
{
    void *d = audio_make_dsp(core, (void *)tap);
    dsp[k] = d;
    return d && !fm.AddDSP(g, idx, d);
}
static int build(void)
{
    void *d = NULL;
    int i, c;
    /* measuring points around the compressors */
    if ((i = find(grp[B_SFX], DT_COMP, &d)) < 0 || !add_tap(grp[B_SFX], i, T_SFX_POST) || !add_tap(grp[B_SFX], i + 2, T_SFX_PRE)) return 2;
    if ((i = find(grp[B_AMB], DT_COMP, &d)) < 0 || !add_tap(grp[B_AMB], i, T_AMB_POST) || !add_tap(grp[B_AMB], i + 2, T_AMB_PRE)) return 3;
    if ((i = find(grp[B_MASTER], DT_LOWPASS, &d)) < 0 || !add_tap(grp[B_MASTER], i, T_MST_PRE)) return 4;
    if (!add_tap(grp[B_SFX], -3, T_SFX_IN) || !add_tap(grp[B_MUSIC], 0, T_MUSIC) || !add_tap(grp[B_INTRO], 0, T_INTRO) || !add_tap(grp[B_MREV], 0, T_MREV) || !add_tap(grp[B_UI], 0, T_UI)) return 5;
    for (c = 0; c < C_N; c++) {
        if (fm.NewGroup(core, (void *)"nc kind", &cat[c]) || !add_tap(cat[c], 0, T_CAT + c) || fm.AddGroup(grp[B_SFX], cat[c], 1, NULL)) return 6;
        if (fm.NewGroup(core, (void *)"nc loops", &bedg[c]) || !add_tap(bedg[c], 0, T_BED + c) || fm.AddGroup(cat[c], bedg[c], 1, NULL)) return 7;
    }
    memset(slot, 0, sizeof slot);
    for (i = 0; i < NSLOT; i++) if (fm.NewGroup(core, (void *)"nc slot", &slot[i].g) || !add_tap(slot[i].g, 0, T_SLOT + i) || fm.AddGroup(cat[0], slot[i].g, 1, NULL)) return 8;
    return 0;
}

static void count_voices(void)
{
    int i, n = 0;
    for (i = 0; i < 1024; i++) {
        void *c = NULL, *s = NULL;
        int virt = 1, type, fmt = 0, ch, bits;
        unsigned mode = 0;
        if (fm.Channel(core, i, &c)) break;
        if (!c || fm.Virtual(c, &virt) || virt || fm.Sound(c, &s) || !s || fm.Format(s, &type, &fmt, &ch, &bits) || fm.Mode(s, &mode)) continue;
        n += fmt == 5 && !(mode & 0x80u);                        /* float: comes out of a decoder; streams have their own */
    }
    voices = n;
    InterlockedIncrement(&voices_seq);
}
static int __stdcall on_core(void *sys, unsigned type, void *a, void *b, void *user)
{
    static double next_sweep, next_count;
    static LONG taken;
    double t = now_sec();
    int i, ok = 1;
    (void)sys; (void)type; (void)a; (void)b; (void)user;
    if (routing == 3) {                                          /* set-up, on the thread that also starts and frees the sounds */
        built = build();
        if (!built) more_decoders();
        routing = built ? 0 : 2;
        return 0;
    }
    if (routing != 1) { if (routing == 2) { taken = fresh_n; npend = 0; leak = 1; next_sweep = 0; routing = 1; } else return 0; }
    if (fresh_n - taken > PEND) { taken = fresh_n - PEND; leak = 1; }
    for (; taken != fresh_n; taken++) { Fresh *p = &fresh[taken & (PEND - 1)]; pend_add(p->inst, p->pos, p->real, p->mute, 0); }
    if (leak && t >= next_sweep) { leak = 0; next_sweep = t + 0.25; sweep(); }
    for (i = 0; i < npend; ) if (sort_one(i)) pend[i] = pend[--npend]; else i++;
    for (i = 0; i < NSLOT; i++) if (slot[i].used) {
        if (is_empty(i)) { if (t - slot[i].t > 0.25) { DUMP_SLOT(i); slot[i].used = 0; } }      /* the mixer may be a few blocks behind */
        else { slot[i].t = t; if (slot[i].ghost || slot[i].off != off_now) ok = 0; }
    }
    slots_synced = ok;
    if (n_muted == 0) { voices = 0; voices_seq++; next_count = 0; } else if (t >= next_count) { next_count = t + 0.05; count_voices(); }
    t = (now_sec() - t) * 1000.0;
    if (t > cb_max) cb_max = t;
    cb_sum += t; cb_n++;
    return 0;
}

/* ------------------------------------------------------------------ settings of the game's effects, game thread */
static void band(Biquad *q, int type, float f, float Q, float gain)      /* FMOD's multiband EQ */
{
    const float w = 6.2831853f * CLAMP(f, 10.0f, 0.49f * (float)aud_rate) / (float)aud_rate, c = cosf(w), al = sinf(w) / (2.0f * fmaxf(Q, 0.05f)), A = powf(10.0f, gain / 40.0f), s = 2.0f * sqrtf(A) * al;
    float b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    Biquad n;
    switch (type) {
    case 1: case 2: case 3: b1 = 1 - c; b0 = b2 = b1 * 0.5f; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; break;
    case 4: case 5: case 6: b1 = -(1 + c); b0 = b2 = (1 + c) * 0.5f; a0 = 1 + al; a1 = -2 * c; a2 = 1 - al; break;
    case 7: b0 = A * (A + 1 - (A - 1) * c + s); b1 = 2 * A * (A - 1 - (A + 1) * c); b2 = A * (A + 1 - (A - 1) * c - s); a0 = A + 1 + (A - 1) * c + s; a1 = -2 * (A - 1 + (A + 1) * c); a2 = A + 1 + (A - 1) * c - s; break;
    case 8: b0 = A * (A + 1 + (A - 1) * c + s); b1 = -2 * A * (A - 1 + (A + 1) * c); b2 = A * (A + 1 + (A - 1) * c - s); a0 = A + 1 - (A - 1) * c + s; a1 = 2 * (A - 1 - (A + 1) * c); a2 = A + 1 - (A - 1) * c - s; break;
    case 9: b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A; a0 = 1 + al / A; a1 = -2 * c; a2 = 1 - al / A; break;
    default: q->on = 0; return;
    }
    n.b0 = b0 / a0; n.b1 = b1 / a0; n.b2 = b2 / a0; n.a1 = a1 / a0; n.a2 = a2 / a0; n.on = 1;
    *q = n;
}
static void settings(void)
{
    static void *s_sfx, *s_rev, *s_amb, *eq, *lp, *of;
    static unsigned n;
    float vm = 1, vo = 1, vs = 0, va = 0, ls = 1, lr = 1, la = 0, w;
    int i;
    if (of != grp[B_SFX]) { of = grp[B_SFX]; n = 0; find(grp[B_SFX], DT_SEND, &s_sfx); find(grp[B_REV], DT_SEND, &s_rev); find(grp[B_AMB], DT_SEND, &s_amb); find(grp[B_SFX], DT_EQ, &eq); find(grp[B_MASTER], DT_LOWPASS, &lp); }
    fm.Volume(grp[B_MASTER], &vm); fm.Volume(grp[B_OUT], &vo); fm.Volume(grp[B_SFX], &vs); fm.Volume(grp[B_AMB], &va);
    if (s_sfx) fm.GetF(s_sfx, 1, &ls, NULL, 0);
    if (s_rev) fm.GetF(s_rev, 1, &lr, NULL, 0);
    if (s_amb) fm.GetF(s_amb, 1, &la, NULL, 0);
    lv_sfx = (ls * lr * vo + vs) * vm; lv_amb = (la * vo + va) * vm; lv_mus = vm;
    if (lp && !fm.GetF(lp, 0, &w, NULL, 0)) { w *= 6.2831853f / (float)aud_rate; coef.lp = w / (1.0f + w); }
    if (eq && n++ % 8 == 0) for (i = 0; i < 5; i++) {
        int t = 0; float f = 1000, Q = 1, g = 0;
        fm.GetI(eq, i * 4, &t, NULL, 0); fm.GetF(eq, i * 4 + 1, &f, NULL, 0); fm.GetF(eq, i * 4 + 2, &Q, NULL, 0); fm.GetF(eq, i * 4 + 3, &g, NULL, 0);
        band(&coef.q[i], t, f, Q, g);
    }
}

/* ------------------------------------------------------------------ set-up */
static int load(void)
{
    HMODULE hc = GetModuleHandleA("fmod.dll"), hs = GetModuleHandleA("fmodstudio.dll");
    int ok = 1;
#define G(m, f, n) do { if (!(*(void **)&fm.f = audio_proc(m, n))) { nlog("tracks: %s is missing", n); ok = 0; } } while (0)
    G(hs, GetBus, "FMOD_Studio_System_GetBus"); G(hs, BusGroup, "FMOD_Studio_Bus_GetChannelGroup"); G(hs, BusLock, "FMOD_Studio_Bus_LockChannelGroup");
    G(hs, InstGroup, "FMOD_Studio_EventInstance_GetChannelGroup"); G(hs, InstDesc, "FMOD_Studio_EventInstance_GetDescription"); G(hs, Path, "FMOD_Studio_EventDescription_GetPath");
    G(hc, Channel, "FMOD_System_GetChannel"); G(hc, Virtual, "FMOD_Channel_IsVirtual"); G(hc, Sound, "FMOD_Channel_GetCurrentSound"); G(hc, Format, "FMOD_Sound_GetFormat"); G(hc, Mode, "FMOD_Sound_GetMode");
    G(hs, EventByID, "FMOD_Studio_System_GetEventByID");
    G(hs, GetID, "FMOD_Studio_EventDescription_GetID");
    G(hs, OneShot, "FMOD_Studio_EventDescription_IsOneshot"); G(hs, Property, "FMOD_Studio_EventDescription_GetUserProperty");
    G(hs, Banks, "FMOD_Studio_System_GetBankList"); G(hs, Events, "FMOD_Studio_Bank_GetEventList"); G(hs, Insts, "FMOD_Studio_EventDescription_GetInstanceList");
    G(hc, Parent, "FMOD_ChannelGroup_GetParentGroup"); G(hc, Volume, "FMOD_ChannelGroup_GetVolume"); G(hc, NumDSP, "FMOD_ChannelGroup_GetNumDSPs"); G(hc, NumGroups, "FMOD_ChannelGroup_GetNumGroups"); G(hc, GetDSP, "FMOD_ChannelGroup_GetDSP");
    G(hc, NewGroup, "FMOD_System_CreateChannelGroup"); G(hc, AddGroup, "FMOD_ChannelGroup_AddGroup"); G(hc, AddDSP, "FMOD_ChannelGroup_AddDSP"); G(hc, Type, "FMOD_DSP_GetType");
    G(hc, GetF, "FMOD_DSP_GetParameterFloat"); G(hc, GetI, "FMOD_DSP_GetParameterInt"); G(hc, SetCallback, "FMOD_System_SetCallback");
    return ok;
}
/* game thread, once per frame while the main tap is attached */
void tracks_tick(void *st, void *co)
{
    static double t_log, t_begin;
    static unsigned n;
    double t = now_sec();
    int i;
    if (st != studio) { studio = st; core = co; state = 0; routing = 0; memset(grp, 0, sizeof grp); memset(dsp, 0, sizeof dsp); n_muted = 0; }
    if (state < 0) return;
    if (state == 0) {
        if (!load() || !g_real_event_start || !g_real_event_stop) { state = -1; return; }
        memset(bus, 0, sizeof bus);
        state = 1; t_begin = t;
    }
    if (state == 1) {
        int have = 0;
        if (n++ % 8) return;
        for (i = 0; i < B_N; i++) {
            if (!bus[i]) { if (!fm.GetBus(studio, (void *)bus_path[i], &bus[i])) fm.BusLock(bus[i]); else bus[i] = NULL; }
            else if (!grp[i] && fm.BusGroup(bus[i], &grp[i])) grp[i] = NULL;
            have += grp[i] != NULL;
        }
        if (have < B_N) { if (t - t_begin > 60.0) { nlog("tracks: only %d of %d buses found, separate tracks are off", have, B_N); state = -1; } return; }
        settings();
        built = 0; routing = 3; state = 2;
        if (fm.SetCallback(core, (void *)on_core, 0x400)) { nlog("tracks: no callback, separate tracks are off"); routing = 0; state = -1; return; }      /* PREUPDATE */
    }
    if (state == 2) {
        if (built) { nlog("tracks: set-up failed at step %ld, separate tracks are off", built); state = -1; return; }
        if (routing != 1) return;
        state = 3; t_log = t;
        nlog("tracks: separate sound tracks are on");
    }
    settings();
    if (t - t_log > 30.0) {
        nlog("tracks: %u sounds sorted, %u kept for the replay (%u let go early), %d waiting, %u sweeps, %.4f%% of the effects unsorted, %u without a slot (at most %.0f ms off), %u blocks too late, %u joins, %d limits raised, sorting took %.3f ms, %.2f at most",
             n_sorted, n_kept, n_given, npend, n_sweep, e_all > 0 ? 100.0 * e_leak / e_all : 0.0, n_full, full_off / 48.0, n_late, n_jump, n_room, cb_n ? cb_sum / cb_n : 0.0, cb_max);
        t_log = t; e_all = e_leak = 0; n_sorted = n_sweep = n_kept = n_given = n_full = n_late = n_jump = 0; full_off = 0; cb_max = cb_sum = 0; cb_n = 0;
    }
}
int  tracks_on(void) { return routing == 1 && enabled; }
void tracks_enable(int on) { enabled = on; }                     /* only whether they are offered: the main track needs them when the game is slow */
