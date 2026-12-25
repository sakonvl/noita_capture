/* camera.c - the camera the picture was really drawn with. What the mod API reports lacks the screen shake (at full strength over
 * 5 world pixels, 20 pixels at 1080p), but the game's last shader gets the true position as "camera_pos". Reading it back would make
 * the game wait for the driver (up to 1.5 ms), so it is picked up when the game sets it: noita.exe keeps the addresses of the OpenGL
 * functions in its data section, and two of them are replaced by the functions below. If that is not possible, Lua's camera is used. */
#include "nc.h"

#define NEAR_BY 60.0f                                            /* world pixels; further from Lua's camera it cannot be shake */
typedef void  (APIENTRY *UseFn)(GLuint);
typedef void  (APIENTRY *Set2Fn)(GLint, GLfloat, GLfloat);
typedef GLint (APIENTRY *LocFn)(GLuint, const char *);
static UseFn  real_use;
static Set2Fn real_set2;
static LocFn  get_loc;
static GLuint prog;                                              /* the program in use */
/* What the game has bound, noted when it binds it: asking the driver stalls a busy game for up to 4 ms */
typedef void (APIENTRY *BindFn)(GLenum, GLuint);
static BindFn real_fbo, real_fbo_ext;
static UseFn  real_vao;
static GLuint b_vao, b_draw, b_read;
static int    b_ok;
static void note_fbo(GLenum t, GLuint f) { if (t != GL_READ_FRAMEBUFFER) b_draw = f; if (t != GL_DRAW_FRAMEBUFFER) b_read = f; }
static void APIENTRY hook_fbo(GLenum t, GLuint f) { note_fbo(t, f); real_fbo(t, f); }
static void APIENTRY hook_fbo_ext(GLenum t, GLuint f) { note_fbo(t, f); real_fbo_ext(t, f); }
static void APIENTRY hook_vao(GLuint v) { b_vao = v; real_vao(v); }
int  bound_get(GLint *p, GLint *v, GLint *d, GLint *r) { if (!b_ok) return 0; *p = (GLint)prog; *v = (GLint)b_vao; *d = (GLint)b_draw; *r = (GLint)b_read; return 1; }
void bound_set(GLint p, GLint v, GLint d, GLint r) { prog = (GLuint)p; b_vao = (GLuint)v; b_draw = (GLuint)d; b_read = (GLuint)r; }
static struct { GLuint p; GLint loc; } known[64];                /* programs that set something near the camera; loc -1: has no camera_pos */
static int    n_known, fresh, told;
static float  seen_x, seen_y;

static GLint camera_loc(GLuint p)                                /* asks the driver once per program */
{
    int i;
    for (i = 0; i < n_known; i++) if (known[i].p == p) return known[i].loc;
    if (n_known == 64) return -1;
    known[n_known].p = p;
    return known[n_known++].loc = get_loc(p, "camera_pos");
}
static void APIENTRY hook_use(GLuint p) { prog = p; real_use(p); }
static void APIENTRY hook_set2(GLint loc, GLfloat x, GLfloat y)
{
    if (loc >= 0 && prog && fabsf(x - g_live.h.cx) < NEAR_BY && fabsf(y - g_live.h.cy) < NEAR_BY && camera_loc(prog) == loc) { seen_x = x; seen_y = y; fresh = 1; }
    real_set2(loc, x, y);
}

static int slots(const void *was, void *repl)                    /* counts the places in the game's data that hold this address; repl: replaces them */
{
    BYTE *base = (BYTE *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_SECTION_HEADER *s = IMAGE_FIRST_SECTION(nt);
    int i, n = 0;
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++, s++) {
        DWORD_PTR *q = (DWORD_PTR *)(base + s->VirtualAddress), *e = q + s->Misc.VirtualSize / sizeof *q;
        if (!(s->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        for (; q < e; q++) if (*q == (DWORD_PTR)was) { n++; if (repl) *q = (DWORD_PTR)repl; }
    }
    return n;
}

void camera_hook(void)                                           /* once, with the game's OpenGL context */
{
    static int done;
    if (done) return;
    done = 1;
    *(void **)&real_use = (void *)wglGetProcAddress("glUseProgram");
    *(void **)&real_set2 = (void *)wglGetProcAddress("glUniform2f");
    *(void **)&get_loc = (void *)wglGetProcAddress("glGetUniformLocation");
    if (!real_use || !real_set2 || !get_loc || slots((void *)real_use, NULL) != 1 || slots((void *)real_set2, NULL) != 1) {
        nlog("camera: the picture's own camera cannot be read, hitboxes will not follow screen shake");
        return;
    }
    slots((void *)real_use, (void *)hook_use);
    slots((void *)real_set2, (void *)hook_set2);
    *(void **)&real_fbo = (void *)wglGetProcAddress("glBindFramebuffer");
    *(void **)&real_fbo_ext = (void *)wglGetProcAddress("glBindFramebufferEXT");
    *(void **)&real_vao = (void *)wglGetProcAddress("glBindVertexArray");
    if (real_fbo && real_vao) {
        int f = slots((void *)real_fbo, (void *)hook_fbo), v = slots((void *)real_vao, (void *)hook_vao);
        int x = real_fbo_ext && real_fbo_ext != real_fbo ? slots((void *)real_fbo_ext, (void *)hook_fbo_ext) : 0;
        b_ok = f > 0 && v > 0;
        nlog("bindings: %s (%d %d %d)", b_ok ? "noted as the game sets them" : "asked from the driver", f, x, v);
    }
}

void camera_new_frame(void) { fresh = 0; }                       /* Lua has reported the next frame, it is not drawn yet */
void camera_apply(NcHead *h)                                     /* the frame is drawn: replace Lua's camera by the one that was used */
{
    if (!fresh) return;
    fresh = 0;
    h->cx = seen_x + 1.0f; h->cy = seen_y + 1.0f;                /* the shader's position is that of a border of one world pixel; measured */
    if (!told) { told = 1; nlog("camera: read from the picture, including screen shake"); }
}
