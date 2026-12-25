/* overlay.c - text, and the hitbox overlay. Everything is computed from the recorded world coordinates when a frame is shown;
 * nothing of this runs while you play. Sizes are in the game's GUI units (1/360 of the picture's height). */
#include "nc.h"

int g_cat[CAT_N], g_show = (1 << CAT_N) - 1;
void cat_reset(void) { int i; for (i = 0; i < CAT_N; i++) g_cat[i] = g_show >> i & 1; }
const char *const g_cat_name[CAT_N] = { "Entity Hitboxes", "Entity Labels", "Enemy Projectile Hitboxes", "Player Projectile Hitboxes", "Projectile Labels", "Projectile Trails" };
float g_dim = 1.0f;

/* ---- quads. Colour and texture place are said again for every corner: when a colour was only given where it changes, the driver sometimes
 * gave a quad the colour of an earlier one (green edges on enemies). Vertex arrays cure that too, but make the driver slow (see gpu_upload) ---- */
static float vb_u, vb_v, vb_c[4] = { 1, 1, 1, 1 };
#ifdef NC_DUMP
static int old_draw(void) { static int o = -1; if (o < 0) o = getenv("NC_OLD_DRAW") != NULL; return o; }
#endif
void b_color(float r, float g, float b, float a)
{
    vb_c[0] = r; vb_c[1] = g; vb_c[2] = b; vb_c[3] = a;
#ifdef NC_DUMP
    if (old_draw()) glColor4fv(vb_c);
#endif
}
void b_begin(void) { glBegin(GL_QUADS); }
void b_end(void) { glEnd(); }
static void b_tex(float u, float v) { vb_u = u; vb_v = v; }
void b_vert(float x, float y)
{
#ifdef NC_DUMP
    if (old_draw()) { glTexCoord2f(vb_u, vb_v); glVertex2f(x, y); return; }
#endif
    glColor4fv(vb_c); glTexCoord2f(vb_u, vb_v); glVertex2f(x, y);
}

/* ---- the game's font, handed over by Lua ---- */
#define GLYPH_H 11.0f
static struct { uint16_t x; uint8_t w, adv; } glyph[0x500];
static uint8_t *font_px; static int font_w, font_h; static GLuint font_tex;
EXPORT void cap_glyph(int cp, int x, int w, int adv)
{
    if (cp > 0 && cp < 0x500) { glyph[cp].x = (uint16_t)x; glyph[cp].w = (uint8_t)w; glyph[cp].adv = (uint8_t)adv; }
}
EXPORT void cap_font(int w, int h, const uint8_t *rgba)
{
    uint8_t *p = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!p) return;
    memcpy(p, rgba, (size_t)w * (size_t)h * 4u);
    free(font_px); font_px = p; font_w = w; font_h = h;
}

/* ---- label texts are registered once by Lua; frames only carry their number ---- */
#define MAX_LABEL 4096
static char *labels[MAX_LABEL]; static int n_label = 1;
EXPORT int cap_label(const char *s)
{
    int i;
    if (!s || !*s) return 0;
    for (i = 1; i < n_label; i++) if (!strcmp(labels[i], s)) return i;
    if (n_label == MAX_LABEL || !(labels[n_label] = _strdup(s))) return 0;
    return n_label++;
}

static unsigned next_cp(const unsigned char **p)
{
    unsigned c = *(*p)++;
    int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n) c &= 0x3Fu >> n;
    while (n-- && (**p & 0xC0) == 0x80) c = c << 6 | (*(*p)++ & 0x3Fu);
    return c < 0x500 && glyph[c].adv ? c : '?';
}
void font_size(const char *s, float u, float *w, float *h)
{
    const unsigned char *p = (const unsigned char *)s;
    int x = 0;
    while (*p) { unsigned c = next_cp(&p); x += c == ' ' ? 6 : glyph[c].adv; }
    *w = (float)x * u; *h = GLYPH_H * u;
}
static void bind_font(void)
{
    if (!font_tex && font_px) font_tex = gpu_tex(GL_RGBA8, font_w, font_h, GL_RGBA, 0, font_px);
    glBindTexture(GL_TEXTURE_2D, font_tex);
}
static float glyphs(const char *s, float x, float y, float u)    /* inside b_begin() */
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        unsigned c = next_cp(&p);
        float w = (float)glyph[c].w * u, a = (float)glyph[c].x / (float)font_w, b = (float)(glyph[c].x + glyph[c].w) / (float)font_w;
        if (c != ' ') {
            b_tex(a, 0); b_vert(x, y); b_tex(b, 0); b_vert(x + w, y);
            b_tex(b, 1); b_vert(x + w, y + GLYPH_H * u); b_tex(a, 1); b_vert(x, y + GLYPH_H * u);
        }
        x += (c == ' ' ? 6.0f : (float)glyph[c].adv) * u;
    }
    return x;
}
float font_draw(const char *s, float x, float y, float u, float r, float g, float b, float a)
{
    if (!font_px) return x;
    glEnable(GL_TEXTURE_2D);
    bind_font();
    b_color(r, g, b, a);
    b_begin(); x = glyphs(s, x, y, u); b_end();
    glDisable(GL_TEXTURE_2D);
    return x;
}
void ui_text(const char *s, float x, float y, float u, float r, float g, float b) { font_draw(s, x, y, u, r * g_dim, g * g_dim, b * g_dim, 1.0f); }

static void quad(float x0, float y0, float x1, float y1) { b_vert(x0, y0); b_vert(x1, y0); b_vert(x1, y1); b_vert(x0, y1); }
void ui_rect(float x0, float y0, float x1, float y1, float r, float g, float b, float a)
{
    glDisable(GL_TEXTURE_2D);
    b_color(r * g_dim, g * g_dim, b * g_dim, a);
    b_begin(); quad(x0, y0, x1, y1); b_end();
}
static void frame4(float x0, float y0, float x1, float y1, float t)
{
    quad(x0, y0, x1, y0 + t); quad(x0, y1 - t, x1, y1); quad(x0, y0 + t, x0 + t, y1 - t); quad(x1 - t, y0 + t, x1, y1 - t);
}
void ui_frame(float x0, float y0, float x1, float y1, float t, float r, float g, float b, float a)
{
    glDisable(GL_TEXTURE_2D);
    b_color(r * g_dim, g * g_dim, b * g_dim, a);
    b_begin(); frame4(x0, y0, x1, y1, t); b_end();
}
void ui_image(GLuint tex, float x0, float y0, float x1, float y1, float c)
{
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex);
    b_color(c * g_dim, c * g_dim, c * g_dim, 1.0f);
    b_begin();
    b_tex(0, 0); b_vert(x0, y0); b_tex(1, 0); b_vert(x1, y0); b_tex(1, 1); b_vert(x1, y1); b_tex(0, 1); b_vert(x0, y1);
    b_end();
    glDisable(GL_TEXTURE_2D);
}

/* ---- the overlay ---- */
typedef struct { float ox, oy, kx, ky, u, w, h; } View;           /* world -> pixels */
#define VX(v, wx) ((v)->ox + (wx) * (v)->kx)
#define VY(v, wy) ((v)->oy + (wy) * (v)->ky)
static void color(int kind, float a)
{
    if (kind == K_PLAYER) b_color(0, 1, 0, a);
    else if (kind == K_PROJ_PLAYER) b_color(0, 160.0f / 255.0f, 1, a);
    else b_color(1, 0, 0, a);
}

/* the path of the last 2/3 s of every projectile, still fading for 1/2 s after it is gone */
static void trails(LONG idx, const View *v, const uint32_t *now, float frac)
{
    static struct { uint32_t eid; float last, prev, x, y; } tab[8192];
    static uint32_t buf[REC_DATA_MAX / 4 + 1];
    static float coarse = 1.0f;                                  /* very many projectiles: dots further apart instead of trails cut short */
    static LONG drawn = -1;
    int fps = g_mode->fps, len = fps * 2 / 3, linger = fps / 2, k, dots = 0;
    uint32_t seq = 0;
    memset(tab, 0, sizeof tab);
    b_begin();
    for (k = now ? -1 : 0; k <= len + linger && idx - k >= 0; k++) {        /* now: the positions between idx and the next frame */
        uint32_t i;
        const float old = k < 0 ? 0.0f : (float)k + frac;
        const NcHead *h = (const NcHead *)(k < 0 ? now : buf);
        const NcEnt *e;
        if (k >= 0 && (!rec_game_data(idx - k, buf) || (k && h->seq == seq))) continue;                /* a repeated picture */
        seq = h->seq;
        e = (const NcEnt *)(h + 1);
        for (i = 0; i < (uint32_t)h->n_ent; i++, e++) {
            unsigned s = (e->eid * 2654435761u) >> 19, tries = 0;
            float dx, dy, dist;
            int m, steps;
            if (e->kind < K_PROJ_ENEMY || !g_cat[e->kind == K_PROJ_ENEMY ? CAT_PROJ_ENEMY : CAT_PROJ_PLAYER]) continue;
            while (tab[s].eid && tab[s].eid != e->eid && tries++ < 64) s = (s + 1) & 8191;
            if (tab[s].eid != e->eid) {
                if (tab[s].eid || old > (float)linger) continue;
                tab[s].eid = e->eid; tab[s].last = tab[s].prev = old; tab[s].x = e->x; tab[s].y = e->y;
                continue;
            }
            if (old - tab[s].last > (float)len) continue;
            dx = e->x - tab[s].x; dy = e->y - tab[s].y;
            dist = sqrtf(dx * dx * v->kx * v->kx + dy * dy * v->ky * v->ky) / v->u;
            if (dist < 0.01f) continue;
            if (coarse > 1.0f && dist < 2.0f * coarse) continue;    /* wait until it has moved on far enough for the next dot */
            steps = CLAMP((int)(dist / (2.0f * coarse)), 1, 64);
            for (m = 0; m < steps && dots < 40000; m++, dots++) {
                float t = (float)m / (float)steps, age = tab[s].prev - tab[s].last + t * (old - tab[s].prev);
                float f = 1.0f - age / (float)(len + 1), z = (1.0f + 0.5f * f) * v->u * 0.5f, x = VX(v, tab[s].x + dx * t), y = VY(v, tab[s].y + dy * t);
                color(e->kind, (0.67f + 0.33f * f) * (1.0f - tab[s].last / (float)(linger + 1)) * (e->kind == K_PROJ_PLAYER ? 0.5f : 1.0f));
                quad(x - z, y - z, x + z, y + z);
            }
            tab[s].x = e->x; tab[s].y = e->y; tab[s].prev = old;
        }
    }
    b_end();
    if (idx != drawn) { coarse = CLAMP(coarse * (float)dots / 12000.0f, 1.0f, 50.0f); drawn = idx; }
}

typedef struct { float x0, y0, x1, y1; const NcEnt *e; const NcBox *b; int count, over; } Item;
static int cmp_born(const void *a, const void *b)
{
    const Item *p = *(Item *const *)a, *q = *(Item *const *)b;
    if (p->e->label != q->e->label) return p->e->label < q->e->label ? -1 : 1;
    return p->e->born < q->e->born ? -1 : p->e->born > q->e->born ? 1 : p->e->eid < q->e->eid ? -1 : 1;
}

/* the game data at a moment between frame idx and the next one, in the layout of a frame. What exists in only one of them appears or
 * vanishes half way. 0: the two do not belong together (a teleport, a gap) */
int smooth_gap = 1;                                              /* the test leaves frames out */
int overlay_between(LONG idx, float frac, uint32_t *out)
{
    static uint32_t ba[REC_DATA_MAX / 4 + 1], bb[REC_DATA_MAX / 4 + 1];
    static struct { uint32_t eid; int16_t i; uint16_t box; } tab[8192];
    static NcBox box[MAX_BOX];
    static uint8_t used[MAX_ENT];
    const NcHead *a = (const NcHead *)ba, *b = (const NcHead *)bb;
    const NcEnt *ea = (const NcEnt *)(a + 1), *eb = (const NcEnt *)(b + 1);
    const NcBox *xa, *xb;
    NcHead *o = (NcHead *)out;
    NcEnt *eo = (NcEnt *)(o + 1);
    int i, k, ne = 0, nb = 0, at;
    if (!rec_game_data(idx, ba) || !rec_game_data(idx + smooth_gap, bb) || fabsf(a->cw - b->cw) > 0.5f || fabsf(a->cx - b->cx) > 60.0f || fabsf(a->cy - b->cy) > 60.0f) return 0;
    xa = (const NcBox *)(ea + a->n_ent); xb = (const NcBox *)(eb + b->n_ent);
    memset(tab, 0, sizeof tab); memset(used, 0, sizeof used);
    for (i = at = 0; i < b->n_ent; at += eb[i].nbox, i++) {
        unsigned s = (eb[i].eid * 2654435761u) >> 19;
        while (tab[s].eid) s = (s + 1) & 8191;
        tab[s].eid = eb[i].eid; tab[s].i = (int16_t)i; tab[s].box = (uint16_t)at;
    }
#define MIX(p, q) ((p) + ((q) - (p)) * frac)
    for (i = at = 0; i < a->n_ent; at += ea[i].nbox, i++) {
        unsigned s = (ea[i].eid * 2654435761u) >> 19;
        const NcEnt *q = NULL;
        while (tab[s].eid && tab[s].eid != ea[i].eid) s = (s + 1) & 8191;
        if (tab[s].eid) { q = &eb[tab[s].i]; used[tab[s].i] = 1; }
        if (q && (q->kind != ea[i].kind || fabsf(q->x - ea[i].x) > 80.0f || fabsf(q->y - ea[i].y) > 80.0f)) { q = NULL; used[tab[s].i] = 0; }
        if ((!q && frac >= 0.5f) || nb + ea[i].nbox > MAX_BOX) continue;
        eo[ne] = ea[i];
        if (q) { eo[ne].x = MIX(ea[i].x, q->x); eo[ne].y = MIX(ea[i].y, q->y); }
        for (k = 0; k < ea[i].nbox; k++) {
            const NcBox *p = &xa[at + k], *r = q && q->nbox == ea[i].nbox ? &xb[tab[s].box + k] : NULL;
            const float dx = q ? eo[ne].x - ea[i].x : 0.0f, dy = q ? eo[ne].y - ea[i].y : 0.0f;
            NcBox m = { p->x0 + dx, p->y0 + dy, p->x1 + dx, p->y1 + dy };
            if (r) { m.x0 = MIX(p->x0, r->x0); m.y0 = MIX(p->y0, r->y0); m.x1 = MIX(p->x1, r->x1); m.y1 = MIX(p->y1, r->y1); }
            box[nb++] = m;
        }
        ne++;
    }
    for (i = at = 0; frac >= 0.5f && i < b->n_ent; at += eb[i].nbox, i++) {
        if (used[i] || ne >= MAX_ENT || nb + eb[i].nbox > MAX_BOX) continue;
        eo[ne++] = eb[i];
        memcpy(&box[nb], &xb[at], sizeof(NcBox) * eb[i].nbox); nb += eb[i].nbox;
    }
    *o = *a;
    o->seq = ~0u; o->cx = MIX(a->cx, b->cx); o->cy = MIX(a->cy, b->cy); o->n_ent = ne; o->n_box = nb;
#undef MIX
    memcpy(eo + ne, box, sizeof(NcBox) * (size_t)nb);
    return 1;
}

uint32_t g_marked;
static float clip[4], ov_zoom = 1.0f;
void overlay_clip(float x, float y, float w, float h, float zoom) { clip[0] = x; clip[1] = y; clip[2] = w; clip[3] = h; ov_zoom = zoom; }

void overlay_area(LONG idx, float *x, float *y, float *w, float *h)
{   /* a window that is not 16:9 is recorded with black bars: the game picture is the part between them */
    const VFrame *f = &g_vf[idx % VF_RING];
    float a = f->sw && f->sh ? (float)f->sw / (float)f->sh : *w / *h, iw = fminf(*w, *h * a), ih = fminf(*h, *w / a);
    *x += (*w - iw) * 0.5f; *y += (*h - ih) * 0.5f; *w = iw; *h = ih;
    iw = fminf(*w, *h * 16.0f / 9.0f); ih = iw * 9.0f / 16.0f;   /* the game itself keeps 16:9 inside its window */
    *x += (*w - iw) * 0.5f; *y += (*h - ih) * 0.5f; *w = iw; *h = ih;
}

#ifdef NC_DUMP
/* NC_EDGE: reads the picture back and counts enemy edges that are green, with no player near */
static void edges(const NcEnt *e, int n, const View *v, float x, float y, float w, float h, int H)
{
    static int on = -1; static long pics, seen, wrong, bad_pics;
    static uint8_t *px;
    const NcBox *all = (const NcBox *)(e + n), *b = all, *c;
    const int W = (int)w, HH = (int)h;
    long w0 = wrong;
    int i, j, k, m, q;
    if (on < 0) on = getenv("NC_EDGE") != NULL;
    if (!on || W < 1 || HH < 1 || W > 4000 || HH > 3000) return;
    if (!px) px = (uint8_t *)malloc(4000u * 3000u * 4u);
    glPixelStorei(GL_PACK_ALIGNMENT, 4); glPixelStorei(GL_PACK_ROW_LENGTH, 0);
    glReadPixels((int)x, H - (int)y - HH, W, HH, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (i = 0; i < n; b += e[i].nbox, i++) if (e[i].kind == K_ENEMY) for (k = 0; k < e[i].nbox; k++) {
        const float x0 = VX(v, b[k].x0), y0 = VY(v, b[k].y0), x1 = VX(v, b[k].x1), y1 = VY(v, b[k].y1), z = fmaxf(v->u, 1.0f) * 0.5f;
        const float sx[4] = { (x0 + x1) / 2, (x0 + x1) / 2, x0 + z, x1 - z }, sy[4] = { y0 + z, y1 - z, (y0 + y1) / 2, (y0 + y1) / 2 };
        int near_ = 0;
        for (j = 0, c = all; j < n; c += e[j].nbox, j++) if (e[j].kind == K_PLAYER) for (m = 0; m < e[j].nbox; m++)
            if (VX(v, c[m].x0) < x1 + 4 && VX(v, c[m].x1) > x0 - 4 && VY(v, c[m].y0) < y1 + 4 && VY(v, c[m].y1) > y0 - 4) near_ = 1;
        if (near_) continue;
        for (q = 0; q < 4; q++) {
            const int ix = (int)(sx[q] - x), iy = HH - 1 - (int)(sy[q] - y);
            const uint8_t *p;
            if (ix < 0 || iy < 0 || ix >= W || iy >= HH) continue;
            p = px + ((size_t)iy * (size_t)W + (size_t)ix) * 4u;
            seen++; if (p[1] > 200 && p[0] < 90 && p[2] < 90) wrong++;
        }
    }
    pics++; if (wrong > w0) bad_pics++;
    if (wrong > w0 ? bad_pics < 4 : 0) nlog("edges: %ld green in picture %ld", wrong - w0, pics);
    if (pics % 200 == 0) nlog("edges: %ld pictures, %ld edges looked at, %ld green, in %ld pictures", pics, seen, wrong, bad_pics);
}
#endif

/* the picture of frame idx is at x, y, w, h; frac > 0: a moment between it and the next frame */
void overlay_draw(LONG idx, float frac, float x, float y, float w, float h)
{
    static Item it[MAX_ENT];
    static Item *grp[MAX_ENT];
    static uint32_t buf[REC_DATA_MAX / 4 + 1];
    const int mid = frac > 0.0f && overlay_between(idx, frac, buf), have = mid || rec_game_data(idx, buf);
    const NcHead *hd = (const NcHead *)buf;
    const NcEnt *e;
    const NcBox *b, *bend;
    View v;
    int i, j, k, n = 0, ng = 0;
    if (!have || hd->cw < 1.0f || hd->ch < 1.0f) return;
    overlay_area(idx, &x, &y, &w, &h);
    v.kx = w / hd->cw; v.ky = v.kx; v.ox = x - hd->cx * v.kx; v.oy = y - hd->cy * v.ky; v.u = h / 360.0f / ov_zoom; v.w = w; v.h = h;
    if (ov_zoom > 1.0f) {                                        /* from here on x, y, w, h is what can be seen */
        const float x1 = fminf(x + w, clip[0] + clip[2]), y1 = fminf(y + h, clip[1] + clip[3]);
        x = fmaxf(x, clip[0]); y = fmaxf(y, clip[1]); w = fmaxf(x1 - x, 0.0f); h = fmaxf(y1 - y, 0.0f);
    }
    glScissor((GLint)x, (GLint)((float)g_vh - y - h), (GLsizei)(w + 0.5f), (GLsizei)(h + 0.5f));
    glEnable(GL_SCISSOR_TEST);
    glDisable(GL_TEXTURE_2D);
    if (g_cat[CAT_TRAIL]) trails(idx, &v, mid ? buf : NULL, mid ? frac : 0.0f);

    e = (const NcEnt *)(hd + 1); b = (const NcBox *)(e + hd->n_ent); bend = b + hd->n_box;
    b_begin();
    for (i = 0; i < hd->n_ent && b + e->nbox <= bend; b += e->nbox, i++, e++) {
        Item *t = &it[n];
        int proj = e->kind >= K_PROJ_ENEMY, on = g_cat[!proj ? CAT_ENTITY : e->kind == K_PROJ_ENEMY ? CAT_PROJ_ENEMY : CAT_PROJ_PLAYER];
        NcBox point = { e->x - 1.5f, e->y - 1.5f, e->x + 1.5f, e->y + 1.5f };    /* a projectile without a hitbox: a marker at its position */
        t->e = e; t->b = b; t->count = 1; t->over = 0; t->x0 = t->y0 = 1e9f; t->x1 = t->y1 = -1e9f;
        if (!e->nbox && !proj) continue;
        if (g_marked && e->eid == g_marked) { b_color(1, 1, 0.2f, 1); on = 1; } else color(e->kind, 1.0f);
        for (k = 0; k < (e->nbox ? e->nbox : 1); k++) {
            const NcBox *q = e->nbox ? &b[k] : &point;
            float x0 = VX(&v, q->x0), y0 = VY(&v, q->y0), x1 = VX(&v, q->x1), y1 = VY(&v, q->y1);
            float z = proj ? CLAMP(fminf(x1 - x0, y1 - y0) / v.u / 5.0f, 0.4f, 1.0f) * v.u : v.u;
            z = fmaxf(z, 1.0f);                                  /* thinner than a pixel would leave gaps at 270p */
            if (on) frame4(x0, y0, x1, y1, fminf(z, fminf(x1 - x0, y1 - y0) * 0.5f));      /* the border lies inside the box: its outer edge is the hitbox */
            t->x0 = fminf(t->x0, x0); t->y0 = fminf(t->y0, y0); t->x1 = fmaxf(t->x1, x1); t->y1 = fmaxf(t->y1, y1);
        }
        if (t->x1 < x || t->y1 < y || t->x0 > x + w || t->y0 > y + h) continue;
        n++;
    }
    b_end();
#ifdef NC_DUMP
    edges((const NcEnt *)(hd + 1), hd->n_ent, &v, x, y, w, h, g_vh);
#endif

    /* player projectiles with the same label fired within half a second share one label, on the newest */
    for (i = 0; i < n; i++) if (it[i].e->kind == K_PROJ_PLAYER && it[i].e->label) grp[ng++] = &it[i];
    qsort(grp, (size_t)ng, sizeof grp[0], cmp_born);
    for (i = 0; i < ng; i = j) {
        for (j = i + 1; j < ng && grp[j]->e->label == grp[i]->e->label && grp[j]->e->born - grp[i]->e->born <= 30u; j++) grp[j - 1]->count = 0;
        grp[j - 1]->count = j - i;
    }
    /* labels fade where three or more entities overlap */
    for (i = 0; i < n; i++)
        for (j = i + 1; j < n; j++)
            if (it[i].x0 <= it[j].x1 && it[i].x1 >= it[j].x0 && it[i].y0 <= it[j].y1 && it[i].y1 >= it[j].y0) { it[i].over++; it[j].over++; }
    if (font_px) {
        glEnable(GL_TEXTURE_2D);
        bind_font();
        b_begin();
        for (i = n - 1; i >= 0; i--) {                           /* the player and enemies come first in the list: they end up on top */
            char s[280];
            float a = 1.0f, ly = it[i].y0 - 10.0f * v.u;
            int id = it[i].e->label;
            if (!id || id >= n_label || !it[i].count || !g_cat[it[i].e->kind >= K_PROJ_ENEMY ? CAT_PROJ_LABEL : CAT_ENTITY_LABEL]) continue;
            if (it[i].over > 1) a = fmaxf(0.3f, 1.0f - (float)(it[i].over - 1) * 0.25f);
            if (it[i].count > 1) snprintf(s, sizeof s, "%.255s x%d", labels[id], it[i].count); else snprintf(s, sizeof s, "%.255s", labels[id]);
            b_color(0, 0, 0, a); glyphs(s, it[i].x0 + v.u, ly + v.u, v.u);
            b_color(1, 1, 1, a); glyphs(s, it[i].x0, ly, v.u);
        }
        b_end();
        glDisable(GL_TEXTURE_2D);
    }
    glDisable(GL_SCISSOR_TEST);
}
