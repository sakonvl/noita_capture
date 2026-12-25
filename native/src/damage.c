/* damage.c - the hits the player took from enemies. Lua reports a hit in the game frame it happened in, before that frame's game
 * data is submitted, so a hit carries the number of exactly that frame. Hits of one enemy within a third of a second are one line,
 * like the red number in the game. */
#include "nc.h"
#define MAX_EV 512
#define ROWS   12
#define MERGE  20u

typedef struct { uint32_t seq; float hp; int eid, proj, fatal; uint32_t cam; char key[48], name[64]; } Ev;
static Ev ev[MAX_EV]; static int n_ev;                           /* n_ev counts all, the last MAX_EV are kept */

static int next_proj, next_fatal;
void damage_clear(void) { n_ev = 0; }
void damage_hit(int proj, int fatal) { next_proj = proj; next_fatal = fatal; }
void damage_event(const char *key, const char *name, double hp, int eid)
{
    uint32_t seq = g_live.h.seq + 1u;
    int i, proj = next_proj, fatal = next_fatal;
    Ev *e;
    next_proj = next_fatal = 0;
    for (i = n_ev - 1; i >= 0 && i >= n_ev - 32; i--) {
        e = &ev[i % MAX_EV];
        if (eid && e->eid == eid && seq - e->seq <= MERGE) { e->hp += (float)hp; e->fatal |= fatal; e->proj = proj; e->cam = seq; return; }
    }
    e = &ev[n_ev++ % MAX_EV];
    e->seq = seq; e->hp = (float)hp; e->eid = eid; e->proj = proj; e->fatal = fatal; e->cam = seq;
    snprintf(e->key, sizeof e->key, "%s", key ? key : ""); snprintf(e->name, sizeof e->name, "%s", name && *name ? name : e->key);
}

int damage_list(LONG first, LONG last, Hit *out, int max)        /* for the auto cam */
{
    LONG f;
    int i, n = 0;
    for (i = n_ev > MAX_EV ? n_ev - MAX_EV : 0; i < n_ev && n < max; i++) {
        const Ev *e = &ev[i % MAX_EV];
        if ((int32_t)(e->cam - g_vf[first % VF_RING].seq) < 0) continue;
        for (f = first; f <= last && (int32_t)(g_vf[f % VF_RING].seq - e->cam) < 0; f++) {}
        if (f > last) { if (!e->fatal) continue; f = last; }     /* nothing is recorded after a death */
        out[n].idx = f; out[n].eid = e->eid; out[n].proj = e->proj; out[n].fatal = e->fatal; out[n].hp = e->hp; n++;
    }
    return n;
}

/* gfx/animal_icons.bin: "NCIC", count, then per icon a 48 byte name and 16x16 RGBA */
static uint8_t *bin; static uint32_t n_icon; static GLuint *icon_tex;
static GLuint icon(const char *key)
{
    static int tried;
    char k[48];
    uint32_t i;
    int pass;
    if (!tried) {
        char p[MAX_PATH + 32];
        FILE *f;
        long n;
        tried = 1;
        snprintf(p, sizeof p, "%s\\gfx\\animal_icons.bin", g_mod);
        if ((f = fopen(p, "rb"))) {
            fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
            bin = n > 8 ? (uint8_t *)malloc((size_t)n) : NULL;
            if (bin && fread(bin, 1, (size_t)n, f) == (size_t)n && !memcmp(bin, "NCIC", 4)) { memcpy(&n_icon, bin + 4, 4); if (n_icon > (uint32_t)(n - 8) / 1072u) n_icon = (uint32_t)(n - 8) / 1072u; }
            fclose(f);
        }
        icon_tex = (GLuint *)calloc(n_icon + 1u, sizeof(GLuint));
        if (!n_icon) nlog("damage log: gfx/animal_icons.bin not found, showing names instead");
    }
    snprintf(k, sizeof k, "%s", key);
    for (pass = 0; pass < 2; pass++) {
        char *u;
        for (i = 0; i < n_icon; i++) {
            const uint8_t *e = bin + 8u + i * 1072u;
            if (strncmp((const char *)e, k, 47)) continue;
            if (!icon_tex[i]) icon_tex[i] = gpu_tex(GL_RGBA8, 16, 16, GL_RGBA, 0, e + 48);
            return icon_tex[i];
        }
        u = strrchr(k, '_');                                     /* variants share the picture of the plain enemy */
        if (!u || (strcmp(u, "_weak") && strcmp(u, "_strong"))) break;
        *u = 0;
    }
    return 0;
}

/* the right column of the editor; frames [first, last]; a click puts the frame to jump to into *jump */
void damage_panel(float S, LONG first, LONG last, LONG now, float mx, float my, int click, LONG *jump)
{
    static struct { const Ev *e; LONG idx; } r[MAX_EV];
    LONG f = first;
    int i, n = 0, cur = -1, top;
    float u = 3.0f * S, x0 = 1380.0f * S, x1 = 1842.0f * S;
    for (i = n_ev > MAX_EV ? n_ev - MAX_EV : 0; i < n_ev; i++) {
        const Ev *e = &ev[i % MAX_EV];
        if (!e->key[0] || (int32_t)(e->seq - g_vf[first % VF_RING].seq) < 0) continue;     /* no name: a death without an enemy */
        while (f <= last && (int32_t)(g_vf[f % VF_RING].seq - e->seq) < 0) f++;    /* the first picture that shows the hit */
        if (f > last) break;
        r[n].e = e; r[n].idx = f;
        if (f <= now) cur = n;
        n++;
    }
    if (!n) { ui_text("No damage taken from enemies.", x0, 157.0f * S, u, 0.6f, 0.6f, 0.6f); return; }
    top = CLAMP(cur - 2, 0, n > ROWS ? n - ROWS : 0);
    for (i = 0; i < ROWS && top + i < n; i++) {
        const Ev *e = r[top + i].e;
        LONG at = r[top + i].idx, sec = (at - first) / g_mode->fps;
        float y = (146.0f + 56.0f * (float)i) * S, c = at <= now ? 1.0f : 0.55f, x = 1452.0f * S;
        int hover = mx >= x0 && mx <= x1 && my >= y && my < y + 52.0f * S;
        GLuint t = icon(e->key);
        char s[128];
        if (hover && click) *jump = CLAMP(first + (sec - 1) * g_mode->fps, first, last);
        snprintf(s, sizeof s, "%ld:%02ld", (long)(sec / 60), (long)(sec % 60));
        ui_text(s, x0, y + 11.0f * S, u, c, c, hover ? 0.45f : c);
        if (t) {
            float z = (float)CLAMP((int)(3.0f * S), 1, 8) * 16.0f, ix = x + (48.0f * S - z) * 0.5f, iy = y + (52.0f * S - z) * 0.5f;
            ui_image(t, ix, iy, ix + z, iy + z, c);
            snprintf(s, sizeof s, "dealt %d damage.", (int)(e->hp + 0.5f));
            x = 1508.0f * S;
        } else snprintf(s, sizeof s, "%s dealt %d damage.", e->name, (int)(e->hp + 0.5f));
        ui_text(s, x, y + 11.0f * S, u, c, c, hover ? 0.45f : c);
    }
}
