#include "nc.h"

#define X(t, n) t x##n;
GLX(X)
#undef X
PFNGLBUFFERSTORAGEPROC xBufferStorage;
PFNGLDISPATCHCOMPUTEPROC xDispatchCompute; PFNGLMEMORYBARRIERPROC xMemoryBarrier; PFNGLBINDBUFFERBASEPROC xBindBufferBase; PFNGLCOPYBUFFERSUBDATAPROC xCopyBufferSubData;

static GLuint p_enc, p_dec, p_cs;
static struct { GLint src, ssz, dsz, map, mark; } ue, uc;
static struct { GLint src, vsz, win, rect; } ud;

static void *getp(const char *n)
{
    void *p = (void *)wglGetProcAddress(n);
    return ((intptr_t)p >= -1 && (intptr_t)p <= 3) ? NULL : p;
}

/* RGB (bottom-up, like every GL picture) -> one 8-bit image holding a top-down NV12 frame: BT.709, limited range.
 * Same size: exact pixels. Larger: nearest. Smaller: area average (4 bilinear taps cover up to 4:1). Other shapes than
 * the target are centred on black. The first and last rows carry a frame mark: when both have arrived in the mapped
 * buffer the transfer is complete, which is how the writer thread knows without asking the driver anything. */
#define NV12_GLSL \
    "uniform sampler2D src; uniform vec2 ssz, dsz; uniform vec4 map; uniform float mark;\n" \
    "vec3 S(vec2 p){ vec2 t=(p-map.xy)/map.zw; if(t.x<0.||t.y<0.||t.x>1.||t.y>1.) return vec3(0.);\n" \
    " vec2 s=vec2(t.x,1.-t.y)*ssz, r=ssz/map.zw;\n" \
    " if(r.x<1.001) return textureLod(src,(floor(s)+.5)/ssz,0.).rgb;\n" \
    " vec2 d=r*.25; return .25*(textureLod(src,(s-d)/ssz,0.).rgb+textureLod(src,(s+d)/ssz,0.).rgb\n" \
    "  +textureLod(src,(s+vec2(d.x,-d.y))/ssz,0.).rgb+textureLod(src,(s+vec2(-d.x,d.y))/ssz,0.).rgb); }\n" \
    "const vec3 L=vec3(.2126,.7152,.0722);\n" \
    "float B(float x, float row){\n" \
    " if(row<0.||row>=dsz.y*1.5) return mark;\n" \
    " if(row<dsz.y) return (16.+219.*dot(S(vec2(x,row+.5)),L))/255.;\n" \
    " vec2 c=vec2(floor(x*.5)*2.+1.,(row-dsz.y)*2.+1.);\n" \
    " vec3 k=.25*(S(c+vec2(-.5,-.5))+S(c+vec2(.5,-.5))+S(c+vec2(-.5,.5))+S(c+vec2(.5,.5)));\n" \
    " float y=dot(k,L); return (128.+224.*(mod(floor(x),2.)<.5?(k.b-y)/1.8556:(k.r-y)/1.5748))/255.; }\n"

static const char *fs_enc = "#version 130\n" NV12_GLSL "out vec4 o; void main(){ o=vec4(B(gl_FragCoord.x,floor(gl_FragCoord.y)-1.)); }\n";
/* the same as a compute shader that writes four bytes at a time into a buffer */
static const char *cs_enc =
    "#version 430\n"
    "layout(local_size_x=8,local_size_y=8) in; layout(std430,binding=0) writeonly buffer Out { uint o[]; };\n" NV12_GLSL
    "void main(){ uvec2 g=gl_GlobalInvocationID.xy; uint w=uint(dsz.x)/4u; if(g.x>=w||g.y>=uint(dsz.y*1.5)+2u) return;\n"
    " float x=float(g.x)*4.+.5, r=float(g.y)-1.; o[g.y*w+g.x]=packUnorm4x8(vec4(B(x,r),B(x+1.,r),B(x+2.,r),B(x+3.,r))); }\n";


/* a decoded NV12 frame (one 8-bit texture) drawn as a picture */
static const char *fs_dec =
    "#version 130\n"
    "uniform sampler2D src; uniform vec2 vsz; uniform float win; uniform vec4 rect; out vec4 o;\n"
    "vec3 P(vec2 s){ ivec2 i=ivec2(clamp(s,vec2(0.),vsz-1.)); int h=int(vsz.y), cx=(i.x/2)*2;\n"
    " float y=(texelFetch(src,i,0).r*255.-16.)/219., u=(texelFetch(src,ivec2(cx,h+i.y/2),0).r*255.-128.)/224.,\n"
    "  v=(texelFetch(src,ivec2(cx+1,h+i.y/2),0).r*255.-128.)/224.;\n"
    " return clamp(vec3(y+1.5748*v,y-.18732*u-.46812*v,y+1.8556*u),0.,1.); }\n"
    "void main(){ vec2 s=(vec2(gl_FragCoord.x,win-gl_FragCoord.y)-rect.xy)/rect.zw*vsz, r=vsz/rect.zw;\n"
    " if(r.x<1.001){ o=vec4(P(s),1.); return; } vec2 d=r*.25;\n"
    " o=vec4(.25*(P(s-d)+P(s+d)+P(s+vec2(d.x,-d.y))+P(s+vec2(-d.x,d.y))),1.); }\n";

static GLuint program_cs(void)
{
    GLuint p = xCreateProgram(), s = xCreateShader(GL_COMPUTE_SHADER);
    GLint ok = 0;
    xShaderSource(s, 1, &cs_enc, NULL);
    xCompileShader(s);
    xGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) { char b[512]; xGetShaderInfoLog(s, sizeof b, NULL, b); nlog("gpu: compute shader error: %s", b); }
    xAttachShader(p, s);
    xLinkProgram(p);
    xGetProgramiv(p, GL_LINK_STATUS, &ok);
    xDeleteShader(s);
    return ok ? p : 0;
}

GLuint gpu_program(const char *fs)
{
    static const char *vs = "#version 130\nvoid main(){ gl_Position=gl_ModelViewProjectionMatrix*gl_Vertex; }\n";
    GLuint p = xCreateProgram(), s[2];
    GLint ok = 0;
    int i;
    for (i = 0; i < 2; i++) {
        s[i] = xCreateShader(i ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
        xShaderSource(s[i], 1, i ? &fs : &vs, NULL);
        xCompileShader(s[i]);
        xGetShaderiv(s[i], GL_COMPILE_STATUS, &ok);
        if (!ok) { char b[512]; xGetShaderInfoLog(s[i], sizeof b, NULL, b); nlog("gpu: shader error: %s", b); }
        xAttachShader(p, s[i]);
    }
    xLinkProgram(p);
    xGetProgramiv(p, GL_LINK_STATUS, &ok);
    for (i = 0; i < 2; i++) xDeleteShader(s[i]);
    return ok ? p : 0;
}

int gpu_load(void)
{
    static int state = 0;                                        /* 0 not tried, 1 ok, -1 no */
    const char *miss = NULL;
    if (state) return state > 0;
    state = -1;
#define X(t, n) x##n = (t)getp("gl" #n); if (!x##n) miss = #n;
    GLX(X)
#undef X
    xBufferStorage = (PFNGLBUFFERSTORAGEPROC)getp("glBufferStorage");
    nlog("gpu: %s, OpenGL %s", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
    if (miss) { nlog("gpu: gl%s is missing, recording is not possible", miss); return 0; }
    p_enc = gpu_program(fs_enc); p_dec = gpu_program(fs_dec);
    if (!p_enc || !p_dec) { nlog("gpu: shaders failed, recording is not possible"); return 0; }
#define U(s, p, n) s.n = xGetUniformLocation(p, #n)
    U(ue, p_enc, src); U(ue, p_enc, ssz); U(ue, p_enc, dsz); U(ue, p_enc, map); U(ue, p_enc, mark);
    xDispatchCompute = (PFNGLDISPATCHCOMPUTEPROC)getp("glDispatchCompute"); xMemoryBarrier = (PFNGLMEMORYBARRIERPROC)getp("glMemoryBarrier");
    xBindBufferBase = (PFNGLBINDBUFFERBASEPROC)getp("glBindBufferBase"); xCopyBufferSubData = (PFNGLCOPYBUFFERSUBDATAPROC)getp("glCopyBufferSubData");
    if (xDispatchCompute && xMemoryBarrier && xBindBufferBase && xCopyBufferSubData && xBufferStorage && !getenv("NC_NO_COMPUTE")) p_cs = program_cs();
    if (p_cs) { U(uc, p_cs, src); U(uc, p_cs, ssz); U(uc, p_cs, dsz); U(uc, p_cs, map); U(uc, p_cs, mark); }
    while (glGetError()) {}
    U(ud, p_dec, src); U(ud, p_dec, vsz); U(ud, p_dec, win); U(ud, p_dec, rect);
    state = 1;
    return 1;
}

/* Each glGet* makes the game thread wait for the driver thread (about 0.25 ms each). The four bindings below are the same at
 * the end of every game frame, so where the game's own calls cannot be noted (camera.c) they are read twice a second; everything else is saved by the driver itself. */
static GLint s_prog, s_vao, s_draw, s_read;
static int   s_age = 1 << 20;
double g_ask_ms;                                                 /* how long one question took: next to nothing once the driver works on the game's own thread */
void gpu_enter(int fresh)
{
    const int known = !fresh && s_age < 1 << 20 && bound_get(&s_prog, &s_vao, &s_draw, &s_read);
    if (!known && (fresh || ++s_age > 30)) {
        double t = now_sec();
        glGetIntegerv(GL_CURRENT_PROGRAM, &s_prog);
        g_ask_ms = (now_sec() - t) * 1000.0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &s_vao);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &s_draw); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &s_read);
        s_age = 0;
        bound_set(s_prog, s_vao, s_draw, s_read);
#ifdef NC_DUMP
    } else if (known && getenv("NC_CHECK")) {               /* do the notes agree with the driver? */
        GLint a, b, c, d; static int bad, n;
        glGetIntegerv(GL_CURRENT_PROGRAM, &a); glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &b); glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &c); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &d);
        if (a != s_prog || b != s_vao || c != s_draw || d != s_read) bad++;
        if (++n % 600 == 0) nlog("bindings: %d of %d frames differ (%d %d %d %d / %d %d %d %d)", bad, n, a, b, c, d, s_prog, s_vao, s_draw, s_read);
#endif
    }
    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_VIEWPORT_BIT | GL_SCISSOR_BIT | GL_TEXTURE_BIT | GL_CURRENT_BIT | GL_TRANSFORM_BIT | GL_POLYGON_BIT);
    glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);               /* also the pixel pack / unpack buffer bindings */
    xBindVertexArray(0);
    xActiveTexture(GL_TEXTURE0);
    xBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ROW_LENGTH, 0); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    glPixelStorei(GL_PACK_SKIP_ROWS, 0); glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
    glPixelStorei(GL_PACK_SKIP_PIXELS, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
    glDisable(GL_DEPTH_TEST); glDisable(GL_SCISSOR_TEST); glDisable(GL_STENCIL_TEST); glDisable(GL_CULL_FACE); glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST); glDisable(GL_LIGHTING); glDisable(GL_FOG); glDisable(GL_FRAMEBUFFER_SRGB); glDisable(GL_COLOR_LOGIC_OP);
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    glColorMask(1, 1, 1, 1);
}

void gpu_leave(void)
{
    glPopClientAttrib();
    xBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)s_draw); xBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)s_read);
    glPopAttrib();
    xUseProgram((GLuint)s_prog);
    xBindVertexArray((GLuint)s_vao);
}

int g_vh;
static void push_ortho(double l, double r, double b, double t)
{
    glMatrixMode(GL_PROJECTION); glPushMatrix(); glLoadIdentity(); glOrtho(l, r, b, t, -1.0, 1.0);
    glMatrixMode(GL_TEXTURE);    glPushMatrix(); glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);  glPushMatrix(); glLoadIdentity();
}
void gpu_2d(int w, int h)
{
    push_ortho(0.0, w, h, 0.0);
    glViewport(0, 0, w, h); g_vh = h;
    xUseProgram(0);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
}
void gpu_2d_end(void)
{
    glMatrixMode(GL_MODELVIEW); glPopMatrix();
    glMatrixMode(GL_TEXTURE); glPopMatrix();
    glMatrixMode(GL_PROJECTION); glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
}

GLuint gpu_tex(GLint ifmt, int w, int h, GLenum fmt, int linear, const void *px)
{
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, linear ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, GL_UNSIGNED_BYTE, px);
    return t;
}

/* One byte per pixel into the bound texture. Through a buffer: after many uploads straight from memory, vertex arrays (overlay.c)
 * or questions (g_vh) in a short time the driver gives up its own thread until the game is restarted, and Noita gets slower. */
void gpu_upload(int w, int h, const void *px)
{
    static GLuint b;
    const GLsizeiptr n = (GLsizeiptr)w * h;
    void *m;
    if (!b) xGenBuffers(1, &b);
    xBindBuffer(GL_PIXEL_UNPACK_BUFFER, b);
    xBufferData(GL_PIXEL_UNPACK_BUFFER, n, NULL, GL_STREAM_DRAW);
    m = xMapBufferRange(GL_PIXEL_UNPACK_BUFFER, 0, n, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
    if (m) { memcpy(m, px, (size_t)n); xUnmapBuffer(GL_PIXEL_UNPACK_BUFFER); }
    else xBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, m ? NULL : px);
    xBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
}

GLuint gpu_fbo(GLuint tex)
{
    GLuint f = 0;
    xGenFramebuffers(1, &f);
    xBindFramebuffer(GL_DRAW_FRAMEBUFFER, f);
    xFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    if (xCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) { xDeleteFramebuffers(1, &f); return 0; }
    return f;
}

/* the bound shader over the whole of a w x h target */
void gpu_pass(GLuint fbo, int w, int h)
{
    xBindFramebuffer(GL_FRAMEBUFFER, fbo);
    push_ortho(0.0, 1.0, 0.0, 1.0);
    glViewport(0, 0, w, h); g_vh = h;
    glDisable(GL_BLEND);
    glBegin(GL_TRIANGLES); glVertex2f(0.0f, 0.0f); glVertex2f(2.0f, 0.0f); glVertex2f(0.0f, 2.0f); glEnd();
    gpu_2d_end();
}

static void nv12_setup(GLuint src, int sw, int sh, int dw, int dh, int mark, int cs)
{
    float k = fminf((float)dw / (float)sw, (float)dh / (float)sh), pw = floorf((float)sw * k + 0.5f), ph = floorf((float)sh * k + 0.5f);
    GLint u_src = cs ? uc.src : ue.src, u_ssz = cs ? uc.ssz : ue.ssz, u_dsz = cs ? uc.dsz : ue.dsz, u_map = cs ? uc.map : ue.map, u_mark = cs ? uc.mark : ue.mark;
    xUseProgram(cs ? p_cs : p_enc);
    glBindTexture(GL_TEXTURE_2D, src);
    xUniform1i(u_src, 0);
    xUniform2f(u_ssz, (float)sw, (float)sh);
    xUniform2f(u_dsz, (float)dw, (float)dh);
    xUniform4f(u_map, floorf(((float)dw - pw) * 0.5f), floorf(((float)dh - ph) * 0.5f), pw, ph);
    xUniform1f(u_mark, (float)mark / 255.0f);
}

void gpu_to_nv12(GLuint src, int sw, int sh, int dw, int dh, int mark)
{
    push_ortho(0.0, 1.0, 0.0, 1.0);
    glViewport(0, 0, dw, dh * 3 / 2 + 2); g_vh = dh * 3 / 2 + 2;
    nv12_setup(src, sw, sh, dw, dh, mark, 0);
    glBegin(GL_TRIANGLES); glVertex2f(0.0f, 0.0f); glVertex2f(2.0f, 0.0f); glVertex2f(0.0f, 2.0f); glEnd();
    gpu_2d_end();
}

int gpu_has_compute(void) { return p_cs != 0; }

/* Without any call that waits for the driver: glReadPixels, even into a buffer, held Noita up for 1.2 ms per frame, this for 0.02.
 * The last row, which carries the frame mark, is copied by a command of its own: it arrives after everything else. */
void gpu_to_nv12_buffer(GLuint src, int sw, int sh, int dw, int dh, int mark, GLuint tmp, GLuint dst)
{
    int rows = dh * 3 / 2 + 2, n = dw * rows;
    nv12_setup(src, sw, sh, dw, dh, mark, 1);
    xBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, tmp);
    xDispatchCompute((GLuint)(dw / 4 + 7) / 8u, (GLuint)(rows + 7) / 8u, 1);
    xMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    xBindBuffer(GL_COPY_READ_BUFFER, tmp); xBindBuffer(GL_COPY_WRITE_BUFFER, dst);
    xCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, 0, 0, n - dw);
    xCopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER, n - dw, n - dw, dw);
    xBindBuffer(GL_COPY_READ_BUFFER, 0); xBindBuffer(GL_COPY_WRITE_BUFFER, 0);
    xBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, 0);
    xUseProgram(0);
}

/* inside gpu_2d; the target's height is taken from the viewport */
void gpu_draw_nv12(GLuint tex, int vw, int vh, float x0, float y0, float x1, float y1)
{
    xUseProgram(p_dec);
    glBindTexture(GL_TEXTURE_2D, tex);
    xUniform1i(ud.src, 0);
    xUniform2f(ud.vsz, (float)vw, (float)vh);
    xUniform1f(ud.win, (float)g_vh);
    xUniform4f(ud.rect, x0, y0, x1 - x0, y1 - y0);
    glDisable(GL_BLEND);
    glBegin(GL_QUADS); glVertex2f(x0, y0); glVertex2f(x1, y0); glVertex2f(x1, y1); glVertex2f(x0, y1); glEnd();
    glEnable(GL_BLEND);
    xUseProgram(0);
}
