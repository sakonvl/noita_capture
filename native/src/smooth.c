/* smooth.c - slow motion: the picture at a moment between two frames. (experimental)
 *
 * For every point of the new picture a movement v is looked for, so that the first frame at p - v*t and the second at
 * p + v*(1-t) show the same thing. The game data help a great deal: the camera says how the whole world moves, and every enemy
 * and projectile how it moves itself ("hints"), even if it is far too small and fast for a search.
 *   1 both frames reduced to 480x270, about Noita's own resolution
 *   2 hints: a rectangle per entity, holding its movement
 *   3 cells of 4x4: search around the camera's movement
 *   4 every pixel: the best of the movements around it, the hint, the camera's and none (the interface stands still)
 *   5 the picture in full size; where nothing fits, the nearer one of the real frames */
#include "nc.h"
int g_smooth;

static int W, H, lw, lh, ready;                                  /* ready: 1 ok, -1 this graphics card cannot */
static GLuint rgb[2], low[2], hint, occ, cell, vec, out, f_rgb[2], f_low[2], f_hint, f_occ, f_cell, f_vec, f_out;
static GLuint p_low, p_cell, p_vec, p_out;
static LONG have = -1;

#define HEAD "#version 130\nuniform sampler2D A,B,C,D_,E; uniform vec2 sz, cam; uniform vec4 box; uniform float t, k; out vec4 o;\n"
#define COST "float d(vec2 p, vec2 v){ return dot(abs(textureLod(A,(p-v*t)/sz,0.).rgb-textureLod(B,(p+v*(1.-t))/sz,0.).rgb),vec3(1./3.)); }\n" \
    "float off(vec2 p, vec2 v){ vec2 a=p-v*t, b=p+v*(1.-t); return any(lessThan(min(a,b),box.xy))||any(greaterThan(max(a,b),box.zw)) ? .08 : 0.; }\n" \
    "vec4 H(vec2 p){ vec4 h=textureLod(C,p/sz,0.); return vec4((h.rg-.5)*256.,0.,h.a); }\n"

static const char *fs_low = HEAD "void main(){ vec2 s=gl_FragCoord.xy*k, q=vec2(k*.25); o=vec4(.25*(textureLod(A,(s-q)/sz,0.).rgb+textureLod(A,(s+q)/sz,0.).rgb\n"
    " +textureLod(A,(s+vec2(q.x,-q.y))/sz,0.).rgb+textureLod(A,(s+vec2(-q.x,q.y))/sz,0.).rgb),1.); }\n";
static const char *fs_cell = HEAD COST
    "float S(vec2 p, vec2 v){ float s=0.; for(int y=0;y<4;y++) for(int x=0;x<4;x++) s+=d(p+vec2(x,y)*2.-3.,v); return s/16.+off(p,v); }\n"
    "vec2 bv; float bc; void T(vec2 p, vec2 v, float pen){ float c=S(p,v)+pen; if(c<bc){ bc=c; bv=v; } }\n"
    "void main(){ vec2 p=floor(gl_FragCoord.xy)*4.+2.; bc=1e9; T(p,cam,0.); T(p,vec2(0.),.004);\n"
    " vec4 h=H(p); if(h.a>.5) T(p,h.xy,0.);\n"
    " if(bc>.006) for(int y=-6;y<=6;y++) for(int x=-6;x<=6;x++) T(p,cam+vec2(x,y),.004+.0012*length(vec2(x,y)));\n"
    " vec2 c=bv; if(bc>.006){ for(int i=0;i<9;i++) T(p,c+vec2(i%3-1,i/3-1)*.5,.004); c=bv; for(int i=0;i<9;i++) T(p,c+vec2(i%3-1,i/3-1)*.25,.004); }\n"
    " o=vec4(bv,bc,1.); }\n";
static const char *fs_vec = HEAD COST
    "float S(vec2 p, vec2 v){ float s=2.*d(p,v); for(int y=-1;y<=1;y++) for(int x=-1;x<=1;x++) s+=d(p+vec2(x,y),v); return s/11.+off(p,v); }\n"
    "vec2 bv; float bc; void T(vec2 p, vec2 v, float pen){ float c=S(p,v)+pen; if(c<bc){ bc=c; bv=v; } }\n"
    "void main(){ vec2 p=gl_FragCoord.xy; ivec2 g=ivec2(p/4.), m=textureSize(D_,0)-1; bc=1e9;\n"
    " T(p,cam,.002); T(p,vec2(0.),S(p,vec2(0.))<.012?-.02:.003); vec4 h=H(p); if(h.a>.5) T(p,h.xy,-.05);\n"
    " for(int i=0;i<9;i++) T(p,texelFetch(D_,clamp(g+ivec2(i%3-1,i/3-1),ivec2(0),m),0).xy,.004);\n"
    " o=vec4(bv,S(p,bv),1.); }\n";
/* Something known that moves over the background is taken from the nearer real frame, whole, and put on its path: it may turn or
 * flicker, so the two frames need not agree. It is told from the background by looking at the same place in the other frame. */
static const char *fs_out = HEAD
    "vec3 F(sampler2D s, vec2 p){ return texelFetch(s,ivec2(clamp(p,box.xy,box.zw-1.)),0).rgb; }\n"
    "float D(vec3 a, vec3 b){ return dot(abs(a-b),vec3(1./3.)); }\n"
    "void main(){ vec2 p=gl_FragCoord.xy, c=cam*k; if(any(lessThan(p,box.xy))||any(greaterThan(p,box.zw))){ o=vec4(0.,0.,0.,1.); return; }\n"
    " bool near=t<.5; float u=1.-t;\n"
    " vec4 h=textureLod(C,p/sz,0.); vec2 n=(h.rg-.5)*256.*k;\n"
    " vec2 qa=p-c*t, qb=p+c*u; bool ca=textureLod(E,qa/sz,0.).r>.5, cb=textureLod(E,qb/sz,0.).g>.5;\n"
    " vec3 real=(ca==cb?near:cb)?F(A,qa):F(B,qb);\n"
    " bool shot=h.b>.5, slow=length(n-c)<1.5*k;\n"
    " if(h.a>.5&&(shot||!slow)){ vec2 q=near?p-n*t:p+n*u, w=near?q+c:q-c; vec3 x=near?F(A,q):F(B,q), g=near?F(B,w):F(A,w);\n"
    "  bool own=(near?textureLod(E,q/sz,0.).r:textureLod(E,q/sz,0.).g)>.5, over=(near?textureLod(E,w/sz,0.).g:textureLod(E,w/sz,0.).r)>.5;\n"
    "  if(own&&((shot&&slow)||D(x,g)>.05||(over&&(D(F(A,p-n*t),F(B,p+n*u))<.1||D(x,real)>.25)))){ o=vec4(x,1.); return; }\n"
    "  if(shot&&own&&!(ca&&cb)){ o=vec4(real,1.); return; } }\n"       /* over: the thing overlaps itself */
    " vec4 v=textureLod(D_,p/sz,0.); vec2 m=v.xy*k;\n"
    " vec3 good=mix(F(A,p-m*t),F(B,p+m*u),t);\n"         /* tried: no mixing where the two differ, fading where nothing fits: 0.2 dB worse, 0.1 better */
    " o=vec4(mix(good,real,smoothstep(.05,.12,v.z)),1.); }\n";

static GLuint target(GLint fmt, int w, int h, int linear, GLuint *fbo) { GLuint x = gpu_tex(fmt, w, h, GL_RGBA, linear, NULL); *fbo = gpu_fbo(x); if (!*fbo) ready = -1; return x; }
static void drop(GLuint *tex, GLuint *fbo) { if (*tex) glDeleteTextures(1, tex); if (*fbo) xDeleteFramebuffers(1, fbo); *tex = *fbo = 0; }

void smooth_new_clip(void) { have = -1; }
int smooth_bad(void) { return ready < 0; }
void smooth_draw(GLuint tex, float x0, float y0, float x1, float y1)
{
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glEnable(GL_TEXTURE_2D); glDisable(GL_BLEND); glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS); glTexCoord2f(0, 1); glVertex2f(x0, y0); glTexCoord2f(1, 1); glVertex2f(x1, y0); glTexCoord2f(1, 0); glVertex2f(x1, y1); glTexCoord2f(0, 0); glVertex2f(x0, y1); glEnd();
    glDisable(GL_TEXTURE_2D); glEnable(GL_BLEND);
}
int smooth_open(int w, int h)
{
    int i;
    if (!ready && getenv("NC_NO_SMOOTH")) ready = -1;             /* tests */
    if (ready < 0) return 0;
    if (ready && w == W && h == H) return 1;
    for (i = 0; i < 2; i++) { drop(&rgb[i], &f_rgb[i]); drop(&low[i], &f_low[i]); }
    drop(&hint, &f_hint); drop(&occ, &f_occ); drop(&cell, &f_cell); drop(&vec, &f_vec); drop(&out, &f_out);
    W = w; H = h; lw = w > 480 ? 480 : w; lh = lw * h / w; have = -1;
    ready = 1;
    if (!p_low) { p_low = gpu_program(fs_low); p_cell = gpu_program(fs_cell); p_vec = gpu_program(fs_vec); p_out = gpu_program(fs_out); }
    if (!p_low || !p_cell || !p_vec || !p_out) ready = -1;
    for (i = 0; i < 2; i++) { rgb[i] = target(GL_RGBA8, W, H, 1, &f_rgb[i]); low[i] = target(GL_RGBA8, lw, lh, 1, &f_low[i]); }
    hint = target(GL_RGBA16F, lw, lh, 0, &f_hint); occ = target(GL_RGBA8, lw, lh, 0, &f_occ); cell = target(GL_RGBA16F, (lw + 3) / 4, (lh + 3) / 4, 0, &f_cell);
    vec = target(GL_RGBA16F, lw, lh, 0, &f_vec); out = target(GL_RGBA8, W, H, 1, &f_out);
    if (ready < 0) nlog("smooth: this graphics card cannot do it");
    return ready > 0;
}

typedef struct { float cam[2], box[4], k, t; int w, h; } Par;
static void use(GLuint p, const Par *q, GLuint a, GLuint b, GLuint c, GLuint d, GLuint e)
{
    static const char *const name[10] = { "A", "B", "C", "D_", "E", "sz", "cam", "box", "t", "k" };
    static struct { GLuint p; GLint at[10]; } known[4];          /* asked once: every question makes the game wait for the driver */
    const GLuint tex[5] = { a, b, c, d, e };
    const GLint *at;
    int i, s = 0;
    while (s < 3 && known[s].p && known[s].p != p) s++;
    if (known[s].p != p) { known[s].p = p; for (i = 0; i < 10; i++) known[s].at[i] = xGetUniformLocation(p, name[i]); }
    at = known[s].at;
    xUseProgram(p);
    for (i = 4; i >= 0; i--) {
        xActiveTexture((GLenum)(GL_TEXTURE0 + i));
        if (tex[i]) glBindTexture(GL_TEXTURE_2D, tex[i]);
        xUniform1i(at[i], i);
    }
    xUniform2f(at[5], (float)q->w, (float)q->h); xUniform2f(at[6], q->cam[0], q->cam[1]);
    xUniform4f(at[7], q->box[0], q->box[1], q->box[2], q->box[3]);
    xUniform1f(at[8], q->t); xUniform1f(at[9], q->k);
}

/* the movement of everything the game data know, drawn where it is at this moment (hint), and where it was and will be (occ: red, green) */
static void hints(const uint32_t *a, const uint32_t *m, float t, float k, float x0, float y0, const float *cam)
{
    const NcHead *h = (const NcHead *)a, *n = (const NcHead *)m;
    const NcEnt *e = (const NcEnt *)(h + 1), *f = (const NcEnt *)(n + 1);
    const NcBox *b;
    int i, j, c, pass;
    for (pass = 0; pass < 2; pass++) {
        xBindFramebuffer(GL_FRAMEBUFFER, pass ? f_occ : f_hint);
        gpu_2d(lw, lh);
        glDisable(GL_TEXTURE_2D);
        if (pass) glBlendFunc(GL_ONE, GL_ONE); else glDisable(GL_BLEND);
        glClearColor(0, 0, 0, 0); glClear(GL_COLOR_BUFFER_BIT);
        b_begin();
        b = (const NcBox *)(f + n->n_ent);
        for (i = j = 0; i < n->n_ent; b += f[i].nbox, i++) {     /* both lists have the same order */
            const int proj = f[i].kind >= K_PROJ_ENEMY, j0 = j;
            const float more = proj ? 3.5f : 5.0f, least = proj ? 5.5f : 8.0f;
            float l = least, u = least, r = least, d = least, x, y, vx, vy;
            while (j < h->n_ent && e[j].eid != f[i].eid) j++;
            if (j == h->n_ent) { for (j = 0; j < j0 && e[j].eid != f[i].eid; j++) {} if (j == j0) continue; }
            for (c = 0; c < f[i].nbox; c++) {
                l = fmaxf(l, f[i].x - b[c].x0 + more); r = fmaxf(r, b[c].x1 - f[i].x + more);
                u = fmaxf(u, f[i].y - b[c].y0 + more); d = fmaxf(d, b[c].y1 - f[i].y + more);
            }
            x = x0 + (f[i].x - n->cx) * k; y = y0 + (f[i].y - n->cy) * k;
            vx = (f[i].x - e[j].x) / t * k + cam[0]; vy = (f[i].y - e[j].y) / t * k - cam[1];       /* on the screen, y down */
            for (c = 0; c < (pass ? 2 : 1); c++) {
                const float px = pass ? x + vx * (c ? 1.0f - t : -t) : x, py = pass ? y + vy * (c ? 1.0f - t : -t) : y;
                if (pass) b_color(c ? 0.0f : 1.0f, c ? 1.0f : 0.0f, 0.0f, 0.0f); else b_color(vx / 256.0f + 0.5f, -vy / 256.0f + 0.5f, proj ? 1.0f : 0.0f, 1.0f);
                b_vert(px - l * k, py - u * k); b_vert(px + r * k, py - u * k); b_vert(px + r * k, py + d * k); b_vert(px - l * k, py + d * k);
            }
        }
        b_end();
        gpu_2d_end();
    }
}

GLuint smooth_make(GLuint a, GLuint b, LONG idx, float t)
{
    static uint32_t ga[REC_DATA_MAX / 4 + 1], gm[REC_DATA_MAX / 4 + 1];
    const NcHead *h = (const NcHead *)ga, *m = (const NcHead *)gm;
    const VFrame *f = &g_vf[idx % VF_RING];
    const GLuint src[2] = { a, b };
    float x0 = 0, y0 = 0, w = (float)lw, hh = (float)lh, k, s, iw, ih;
    Par q;
    int i;
#ifdef NC_DUMP
    if (getenv("NC_SLOW_SMOOTH")) Sleep(30);
#endif
    t = CLAMP(t, 0.01f, 0.99f);
    if (ready <= 0 || !rec_game_data(idx, ga) || !overlay_between(idx, t, gm) || h->cw < 1.0f) return 0;
    memset(&q, 0, sizeof q);
    if (have != idx) {
        for (i = 0; i < 2; i++) {
            xBindFramebuffer(GL_FRAMEBUFFER, f_rgb[i]);
            gpu_2d(W, H); gpu_draw_nv12(src[i], W, H, 0, 0, (float)W, (float)H); gpu_2d_end();
            q.w = W; q.h = H; q.k = (float)W / (float)lw;
            use(p_low, &q, rgb[i], 0, 0, 0, 0); gpu_pass(f_low[i], lw, lh);
        }
        have = idx;
    }
    s = f->sw && f->sh ? (float)f->sw / (float)f->sh : w / hh;   /* the game's picture inside the video, as in overlay_draw */
    iw = fminf(w, hh * s); ih = fminf(hh, w / s); x0 += (w - iw) * 0.5f; y0 += (hh - ih) * 0.5f; w = iw; hh = ih;
    iw = fminf(w, hh * 16.0f / 9.0f); ih = iw * 9.0f / 16.0f; x0 += (w - iw) * 0.5f; y0 += (hh - ih) * 0.5f; w = iw; hh = ih;
    k = w / h->cw;
    q.w = lw; q.h = lh; q.t = t; q.k = 1.0f;
    q.cam[0] = -(m->cx - h->cx) / t * k; q.cam[1] = (m->cy - h->cy) / t * k;                /* GL's y points up */
    q.box[0] = x0; q.box[1] = (float)lh - y0 - hh; q.box[2] = x0 + w; q.box[3] = (float)lh - y0;
    hints(ga, gm, t, k, x0, y0, q.cam);
    use(p_cell, &q, low[0], low[1], hint, 0, 0); gpu_pass(f_cell, (lw + 3) / 4, (lh + 3) / 4);
    use(p_vec, &q, low[0], low[1], hint, cell, 0); gpu_pass(f_vec, lw, lh);
    q.k = (float)W / (float)lw; q.w = W; q.h = H;
    for (i = 0; i < 4; i++) q.box[i] *= q.k;
    use(p_out, &q, rgb[0], rgb[1], hint, vec, occ); gpu_pass(f_out, W, H);
    xUseProgram(0); xActiveTexture(GL_TEXTURE0); xBindFramebuffer(GL_FRAMEBUFFER, 0);
    return out;
}

#ifdef NC_DUMP
/* How good is it? Leaves out every other frame, makes it from its neighbours (a gap twice as long as in real use) and compares. */
static double err(const uint8_t *a, const uint8_t *b) { uint64_t s = 0; size_t i, n = (size_t)W * (size_t)H * 4u; for (i = 0; i < n; i++) { int d = a[i] - b[i]; if ((i & 3) != 3) s += (uint64_t)(d * d); } return (double)s / ((double)n * 0.75); }
static void grab(GLuint fbo, uint8_t *p) { xBindFramebuffer(GL_READ_FRAMEBUFFER, fbo); glReadPixels(0, 0, W, H, GL_BGRA, GL_UNSIGNED_BYTE, p); }
static double db(double mse) { return mse < 0.01 ? 68.0 : 10.0 * log10(65025.0 / mse); }
extern int smooth_gap;
void smooth_test(LONG first, LONG last)
{
    static Dec d;
    GLuint t[3];
    LONG i, n = 0;
    int j;
    double sum[4] = { 0 }, ms = 0;
    size_t sz;
    uint8_t *p[4];
    if (!smooth_open(g_mode->w, g_mode->h) || !dec_open(&d, W, H, 12, 1)) return;
    sz = (size_t)W * (size_t)H * 4u;
    for (j = 0; j < 4; j++) p[j] = (uint8_t *)malloc(sz);
    for (j = 0; j < 3; j++) t[j] = gpu_tex(GL_R8, W, H * 3 / 2, GL_RED, 0, NULL);
    dec_seek(&d, first, last, -1);
    for (i = first; i + 2 < last; i++) {
        double t0;
        for (j = 0; j < 3; j++) while (!dec_has(&d, i + j) && !d.eof) Sleep(1);
        if (d.eof && !dec_has(&d, i + 2)) break;
        for (j = 2; j >= 0; j--) dec_peek(&d, i + j, t[j]);
        dec_upload(&d, i, t[0]);
        if ((i - first) % 6) continue;
        have = -1; smooth_gap = 2;
        glFinish(); t0 = now_sec();
        if (!smooth_make(t[0], t[2], i, 0.5f)) { smooth_gap = 1; continue; }
        glFinish(); ms += now_sec() - t0;
        grab(f_out, p[0]);
        smooth_gap = 1; grab(f_rgb[0], p[1]); grab(f_rgb[1], p[2]);
        xBindFramebuffer(GL_FRAMEBUFFER, f_rgb[0]); gpu_2d(W, H); gpu_draw_nv12(t[1], W, H, 0, 0, (float)W, (float)H); gpu_2d_end();
        grab(f_rgb[0], p[3]);
        {
            const double hold = db(err(p[1], p[3])), made = db(err(p[0], p[3]));
            double fade;
            size_t b;
            for (b = 0; b < sz; b++) p[2][b] = (uint8_t)((p[1][b] + p[2][b] + 1) / 2);
            fade = db(err(p[2], p[3]));
            sum[0] += hold; sum[1] += fade; sum[2] += made; n++;
            nlog("smooth test: frame %ld: repeat %.1f fade %.1f smooth %.1f dB", (long)i, hold, fade, made);
            if (n % 12 == 1) {
                static const char *const nm[3] = { "made", "fade", "real" };
                int m;
                for (m = 0; m < 3; m++) {
                    char f[MAX_PATH + 40];
                    FILE *o;
                    snprintf(f, sizeof f, "%s\\sm_%05ld_%s.raw", g_out, (long)i, nm[m]);
                    if ((o = fopen(f, "wb"))) { fwrite(p[m == 0 ? 0 : m == 1 ? 2 : 3], 1, sz, o); fclose(o); }
                }
            }
        }
    }
    if (n) nlog("smooth test: %ld pictures, mean: repeat %.2f fade %.2f smooth %.2f dB, %.2f ms each", (long)n, sum[0] / n, sum[1] / n, sum[2] / n, ms / n * 1000.0);
    for (j = 0; j < 4; j++) free(p[j]);
    glDeleteTextures(3, t);
    dec_close(&d);
    have = -1; xBindFramebuffer(GL_FRAMEBUFFER, 0);
}
#endif
