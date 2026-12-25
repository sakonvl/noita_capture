/* view.c - the enlarged part of the replay picture, set by hand (navigator) or by the auto cam, which follows
 * Mina, an enemy, their shots or the last hit Mina took. Its path is worked out in advance for the part that plays. Pixels stay sharp: the picture is enlarged without smoothing. */
#include "nc.h"
#define TARGET 3.0f                                              /* the auto cam's zoom until another is set */
#define MAX_HIT 256

ZView view_clamp(ZView v)
{
    v.z = CLAMP(v.z, 1.0f, ZOOM_MAX);
    v.x = CLAMP(v.x, 0.5f / v.z, 1.0f - 0.5f / v.z); v.y = CLAMP(v.y, 0.5f / v.z, 1.0f - 0.5f / v.z);
    return v;
}

/* mid: a picture made by smooth.c, or 0. The part v of the picture fills x, y, w, h */
void view_draw(GLuint mid, GLuint nv12, int tw, int th, LONG idx, float frac, float x, float y, float w, float h, ZView v)
{
    const float W = w * v.z, H = h * v.z, X = x - (v.x - 0.5f / v.z) * W, Y = y - (v.y - 0.5f / v.z) * H;
    if (v.z > 1.0f) { glScissor((GLint)(x + 0.5f), (GLint)((float)g_vh - y - h + 0.5f), (GLsizei)(w + 0.5f), (GLsizei)(h + 0.5f)); glEnable(GL_SCISSOR_TEST); }
    if (mid) smooth_draw(mid, X, Y, X + W, Y + H); else gpu_draw_nv12(nv12, tw, th, X, Y, X + W, Y + H);
    glDisable(GL_SCISSOR_TEST);
    overlay_clip(x, y, w, h, v.z);
    overlay_draw(idx, mid ? frac : 0.0f, X, Y, W, H);
    overlay_clip(0, 0, 0, 0, 1.0f);
}

/* ------------------------------------------------------------------ auto cam */
static int spot(const uint32_t *d, uint32_t eid, float *x, float *y)     /* eid 0: the player */
{
    const NcHead *h = (const NcHead *)d;
    const NcEnt *e = (const NcEnt *)(h + 1);
    const NcBox *b = (const NcBox *)(e + h->n_ent);
    int i, k;
    for (i = 0; i < h->n_ent; b += e[i].nbox, i++) {
        float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
        if (eid ? e[i].eid != eid : e[i].kind != K_PLAYER) continue;
        *x = e[i].x; *y = e[i].y;
        for (k = 0; k < e[i].nbox; k++) { x0 = fminf(x0, b[k].x0); y0 = fminf(y0, b[k].y0); x1 = fmaxf(x1, b[k].x1); y1 = fmaxf(y1, b[k].y1); }
        if (e[i].nbox) { *x = (x0 + x1) * 0.5f; *y = (y0 + y1) * 0.5f; }
        return 1;
    }
    return 0;
}

static void soften(float *v, LONG a, LONG b, int r)              /* no jerks: twice the mean of the neighbours */
{
    float *t = (float *)malloc(sizeof(float) * (size_t)(b - a + 1));
    LONG i, k;
    int pass;
    for (pass = 0; t && pass < 2; pass++) {
        for (i = a; i <= b; i++) { float s = 0; for (k = i - r; k <= i + r; k++) s += v[CLAMP(k, a, b)]; t[i - a] = s / (float)(2 * r + 1); }
        memcpy(v + a, t, sizeof(float) * (size_t)(b - a + 1));
    }
    free(t);
}

static void stay(Cam *c)                                         /* w: 1 where there was something to follow. Shortly before and a while after too, else the whole picture */
{
    const LONG before = g_mode->fps / 3, after = g_mode->fps * 8 / 5;
    LONG i, seen = -after - 1;
    for (i = 0; i < c->n; i++) { if (c->w[i] > 0.0f) seen = i; else if (i - seen <= after) c->w[i] = 0.5f; }
    seen = c->n + before + 1;
    for (i = c->n - 1; i >= 0; i--) { if (c->w[i] == 1.0f) seen = i; else c->w[i] = c->w[i] > 0.0f || seen - i <= before ? 0.5f : 0.0f; }
    for (i = 0; i < c->n; i++) c->w[i] = c->w[i] > 0.0f ? 1.0f : 0.0f;
    soften(c->w, 0, c->n - 1, g_mode->fps / 8);
}

void cam_free(Cam *c) { free(c->x); free(c->y); free(c->w); memset(c, 0, sizeof *c); }

const char *const g_cam_name[CAM_MODES] = { "Last Hit Taken", "Mina", "Mina's Projectiles", "Mina, then Projectile", "Enemy", "Enemy, then Projectile" };

static int room(Cam *c, LONG a, LONG b)
{
    cam_free(c);
    c->from = c->go = a; c->n = b - a + 1; c->z = TARGET;
    c->x = (float *)calloc((size_t)c->n, 4); c->y = (float *)calloc((size_t)c->n, 4); c->w = (float *)calloc((size_t)c->n, 4);
    if (c->x && c->y && c->w) return 1;
    cam_free(c);
    return 0;
}

/* what a shot hit: whoever it was meant for and is touched by its last place. ~0u: only the ground */
static uint32_t struck(const uint32_t *d, float x, float y, int by_enemy)
{
    const NcHead *h = (const NcHead *)d;
    const NcEnt *e = (const NcEnt *)(h + 1);
    const NcBox *b = (const NcBox *)(e + h->n_ent);
    float best = 12.0f;
    uint32_t r = ~0u;
    int i, k;
    for (i = 0; i < h->n_ent; b += e[i].nbox, i++) {
        if (e[i].kind != (by_enemy ? K_PLAYER : K_ENEMY)) continue;
        for (k = 0; k < e[i].nbox; k++) {
            const float dx = fmaxf(fmaxf(b[k].x0 - x, x - b[k].x1), 0.0f), dy = fmaxf(fmaxf(b[k].y0 - y, y - b[k].y1), 0.0f), m = fmaxf(dx, dy);
            if (m < best) { best = m; r = by_enemy ? 0 : e[i].eid; }
        }
    }
    return r;
}

static int is_shot(const NcEnt *e, uint32_t enemy) { return enemy ? e->kind == K_PROJ_ENEMY && e->owner == enemy : e->kind == K_PROJ_PLAYER; }

/* the last shot of the player (enemy 0) or of one enemy, first seen in frame *at. What a shot itself sets free far away does not count, if there is a real one */
static uint32_t last_shot(uint32_t enemy, LONG first, LONG last, LONG *at)
{
    static uint32_t d[REC_DATA_MAX / 4 + 1];
    const NcHead *h = (const NcHead *)d;
    const NcEnt *e = (const NcEnt *)(h + 1);
    uint32_t newest = 0, near_ = 0, any = 0;
    LONG f, any_at = first;
    int i, fresh = 0;
    for (f = first; f <= last; f++) {
        float x = 0, y = 0;
        uint32_t top = newest;
        int have;
        if (!rec_game_data(f, d)) continue;
        have = spot(d, enemy, &x, &y);
        for (i = 0; i < h->n_ent; i++) if (is_shot(&e[i], enemy) && (!fresh || e[i].born > newest)) {
            if (!any || e[i].born > top) { any = e[i].eid; any_at = f; }
            if (have && fabsf(e[i].x - x) < 48.0f && fabsf(e[i].y - y) < 48.0f) { near_ = e[i].eid; *at = f; }
            if (e[i].born > top) top = e[i].born;
        }
        if (top > newest) { newest = top; fresh = 1; }
    }
    if (!near_) *at = any_at;
    return near_ ? near_ : any;
}

/* Mina or an enemy for the whole part; with a shot: until the last one, then that, then what it hit, then back */
static int cam_follow(Cam *c, uint32_t who, int shot, LONG first, LONG last)
{
    static uint32_t d[REC_DATA_MAX / 4 + 1];
    const int fps = g_mode->fps;
    LONG f, at = last + 1, end = 0;
    uint32_t p = shot ? last_shot(who, first, last, &at) : 0, hit = ~0u;
    float x = 0, y = 0;
    int known = 0, state = 0, miss = 0;                          /* 0 who, 1 the shot, 2 what it hit */
    if (!room(c, first, last)) return 0;
    if (p) c->go = CLAMP(at - fps, first, last);
    for (f = first; f <= last; f++) {
        int ok = 0;
        if (rec_game_data(f, d)) {
            if (p && !state && f == at) state = 1;
            if (state == 1) {
                if (spot(d, p, &x, &y)) { ok = 1; miss = 0; end = f; }
                else if (++miss > 2 || !end) { state = 2; end = f; }
                if (ok || hit == ~0u) hit = struck(d, x, y, who != 0);      /* gone: what it touched last, if anything */
            }
            if (state == 2) {
                if (hit != ~0u) ok = spot(d, hit, &x, &y);
                if (f - end > fps * 3 / 2) state = 3;
            }
            if (state == 0 || state == 3) ok = spot(d, who, &x, &y);
        }
        if (ok && !known) { LONG k; for (k = first; k < f; k++) { c->x[k - first] = x; c->y[k - first] = y; } known = 1; }
        c->x[f - first] = x; c->y[f - first] = y; c->w[f - first] = (float)ok;
    }
    if (!known) { cam_free(c); return 0; }
    stay(c);
    return 1;
}

/* one shot of Mina after the other: each until it is gone and a moment longer, then the newest there is; Mina in between */
static int cam_shots(Cam *c, LONG first, LONG last)
{
    static uint32_t d[REC_DATA_MAX / 4 + 1];
    const NcHead *h = (const NcHead *)d;
    const NcEnt *e = (const NcEnt *)(h + 1);
    uint32_t p = 0, born = 0;
    LONG f, end = 0;
    float x = 0, y = 0;
    int i, known = 0, any = 0;
    if (!room(c, first, last)) return 0;
    for (f = first; f <= last; f++) {
        int ok = 0;
        if (rec_game_data(f, d)) {
            if (p && spot(d, p, &x, &y)) { ok = 1; end = f; }
            if (!ok && (!p || f - end > g_mode->fps * 2 / 5)) {
                uint32_t n = 0, b = 0;
                for (i = 0; i < h->n_ent; i++) if (is_shot(&e[i], 0) && e[i].eid != p && e[i].born >= b && (!any || e[i].born > born)) { n = e[i].eid; b = e[i].born; }
                p = n;
                if (n) { ok = spot(d, n, &x, &y); born = b; end = f; if (!any) { any = 1; c->go = CLAMP(f - g_mode->fps / 2, first, last); } }
                else ok = spot(d, 0, &x, &y);
            }
        }
        if (ok && !known) { LONG k; for (k = first; k < f; k++) { c->x[k - first] = x; c->y[k - first] = y; } known = 1; }
        c->x[f - first] = x; c->y[f - first] = y; c->w[f - first] = (float)ok;
    }
    if (!any) { cam_free(c); return 0; }
    stay(c);
    return 1;
}

#ifdef NC_DUMP
int cam_aim(LONG idx, ZView v, float *sx, float *sy)
{
    static uint32_t d[REC_DATA_MAX / 4 + 1];
    const NcHead *h = (const NcHead *)d;
    const NcEnt *e = (const NcEnt *)(h + 1);
    float r[4] = { 0, 0, (float)g_mode->w, (float)g_mode->h }, x, y;
    int i, k;
    if (!rec_game_data(idx, d)) return 0;
    overlay_area(idx, &r[0], &r[1], &r[2], &r[3]);
    for (i = 0; i < h->n_ent; i++) if (e[i].kind == K_ENEMY) for (k = 0; k < h->n_ent; k++) if (e[k].kind == K_PROJ_ENEMY && e[k].owner == e[i].eid && spot(d, e[i].eid, &x, &y)) {
        x = (r[0] + (x - h->cx) * r[2] / h->cw) / (float)g_mode->w; y = (r[1] + (y - h->cy) * r[2] / h->cw) / (float)g_mode->h;
        *sx = (x - v.x) * v.z + 0.5f; *sy = (y - v.y) * v.z + 0.5f;
        if (*sx > 0.02f && *sx < 0.98f && *sy > 0.02f && *sy < 0.98f) { nlog("aim: enemy %u at %.3f %.3f", e[i].eid, *sx, *sy); return 1; }
    }
    return 0;
}
#endif

uint32_t cam_pick(LONG idx, ZView v, float x, float y)
{
    static uint32_t d[REC_DATA_MAX / 4 + 1];
    const NcHead *h = (const NcHead *)d;
    const NcEnt *e = (const NcEnt *)(h + 1);
    const NcBox *b;
    float r[4] = { 0, 0, (float)g_mode->w, (float)g_mode->h }, best = 1e9f;
    uint32_t found = 0;
    int i, k;
    if (!rec_game_data(idx, d) || h->cw < 1.0f) return 0;
    b = (const NcBox *)(e + h->n_ent);
    overlay_area(idx, &r[0], &r[1], &r[2], &r[3]);
    x = h->cx + ((v.x + (x - 0.5f) / v.z) * (float)g_mode->w - r[0]) * h->cw / r[2];
    y = h->cy + ((v.y + (y - 0.5f) / v.z) * (float)g_mode->h - r[1]) * h->cw / r[2];
    for (i = 0; i < h->n_ent; b += e[i].nbox, i++) if (e[i].kind == K_ENEMY) for (k = 0; k < e[i].nbox; k++) {
        const float a = (b[k].x1 - b[k].x0) * (b[k].y1 - b[k].y0);
        if (x > b[k].x0 - 3 && x < b[k].x1 + 3 && y > b[k].y0 - 3 && y < b[k].y1 + 3 && a < best) { best = a; found = e[i].eid; }
    }
    return found;
}

/* the last hit the player took: a second of the enemy, its shot, the player */
static int cam_hit(Cam *c, LONG first, LONG last)
{
    static Hit hit[MAX_HIT];
    static uint32_t d[REC_DATA_MAX / 4 + 1];
    const int fps = g_mode->fps, n = damage_list(first, last, hit, MAX_HIT), in = fps * 35 / 100, out = fps * 4 / 10;
    int i;
    cam_free(c);
    for (i = n - 1; i >= 0 && i >= n - 8; i--) {                 /* an older one only if nobody was recorded for the newest */
        const LONG h = hit[i].idx;
        LONG shot = h, a, b, f, k;
        float x = 0, y = 0;
        int miss = 0, known = 0;
        for (f = h; hit[i].proj && f >= first && f > h - 3 * fps && miss < 4; f--) {       /* back to where the shot appears */
            if (rec_game_data(f, d) && spot(d, (uint32_t)hit[i].proj, &x, &y)) { shot = f; miss = 0; } else miss++;
        }
        a = CLAMP((shot <= h - 3 * fps + 4 ? shot : shot - fps) - in, first, last);        /* a long flight: only its end */
        b = CLAMP(h + fps * 7 / 10 + out, first, last);
        if (!room(c, a, b)) return 0;
        for (f = a; f <= b; f++) {
            int ok = 0;
            if (rec_game_data(f, d)) {
                if (f >= h) ok = spot(d, 0, &x, &y);
                else if (f >= shot && hit[i].proj) ok = spot(d, (uint32_t)hit[i].proj, &x, &y);
                else ok = spot(d, (uint32_t)hit[i].eid, &x, &y);
            }
            if (ok && !known) { for (k = a; k < f; k++) { c->x[k - a] = x; c->y[k - a] = y; } known = 1; }
            c->x[f - a] = x; c->y[f - a] = y;                    /* gone (dead, exploded): the last place */
        }
        if (!known) { cam_free(c); continue; }
        for (f = a; f <= b; f++) {
            float w = fminf(fminf((float)(f - a + 1) / (float)in, (float)(b - f + 1) / (float)out), 1.0f);
            if (b == last && f > h) w = 1.0f;                    /* the clip ends here (a death): stay close */
            c->w[f - a] = w * w * (3.0f - 2.0f * w);
        }
        nlog("auto cam: last hit at frame %ld (%.0f damage%s) by %d, shot %d seen from %ld, scene %ld-%ld", (long)h, hit[i].hp, hit[i].fatal ? ", fatal" : "", hit[i].eid, hit[i].proj, (long)shot, (long)a, (long)b);
        return 1;
    }
    return 0;
}

int cam_build(Cam *c, int mode, uint32_t enemy, LONG first, LONG last)
{
    const double t = now_sec();
    int ok = 0;
    cam_free(c);
    if (mode == CAM_HIT) ok = cam_hit(c, first, last);
    else if (mode == CAM_MINA || mode == CAM_MINA_SHOT) ok = cam_follow(c, 0, mode == CAM_MINA_SHOT, first, last);
    else if (mode == CAM_SHOTS) ok = cam_shots(c, first, last);
    else if (enemy) ok = cam_follow(c, enemy, mode == CAM_ENEMY_SHOT, first, last);
    if (ok) { soften(c->x, 0, c->n - 1, g_mode->fps / 12); soften(c->y, 0, c->n - 1, g_mode->fps / 12); }
    nlog("auto cam: %s, frames %ld-%ld: %s, shot from %ld, %.0f ms", g_cam_name[mode], (long)first, (long)last, ok ? "found" : "nothing to follow", (long)c->go, (now_sec() - t) * 1000.0);
    return ok;
}

ZView cam_at(const Cam *c, LONG idx, float frac, ZView base)
{
    static uint32_t da[REC_DATA_MAX / 4 + 1], db[REC_DATA_MAX / 4 + 1];
    const NcHead *a = (const NcHead *)da, *b = (const NcHead *)db;
    const LONG i = idx - c->from, j = i + 1 < c->n && frac > 0.0f ? i + 1 : i;
    const float *px = c->x, *py = c->y, *pw = c->w;
    float w, x, y, cx, cy, z1, u, r[4] = { 0, 0, 1, 1 };
    ZView v = base;
    if (i < 0 || i >= c->n || (w = pw[i] + (pw[j] - pw[i]) * frac) <= 0.0f || !rec_game_data(idx, da) || a->cw < 1.0f) return base;
    x = px[i]; y = py[i]; cx = a->cx; cy = a->cy;
    if (j != i && pw[i] > 0.0f && pw[j] > 0.0f) { x += (px[j] - px[i]) * frac; y += (py[j] - py[i]) * frac; }
    if (j != i && rec_game_data(idx + 1, db) && fabsf(b->cx - cx) < 60.0f && fabsf(b->cy - cy) < 60.0f) { cx += (b->cx - cx) * frac; cy += (b->cy - cy) * frac; }
    r[2] = (float)g_mode->w; r[3] = (float)g_mode->h;
    overlay_area(idx, &r[0], &r[1], &r[2], &r[3]);
    x = (r[0] + (x - cx) * r[2] / a->cw) / (float)g_mode->w; y = (r[1] + (y - cy) * r[2] / a->cw) / (float)g_mode->h;
    z1 = c->z;
    v.z = base.z * powf(z1 / base.z, w);
    u = fabsf(z1 - base.z) > 0.01f ? (1.0f / base.z - 1.0f / v.z) / (1.0f / base.z - 1.0f / z1) : w;       /* the place closed in on moves straight to the middle */
    v.x = base.x + (x - base.x) * u; v.y = base.y + (y - base.y) * u;
    return view_clamp(v);
}
