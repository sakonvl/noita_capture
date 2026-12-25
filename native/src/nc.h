/* nc.h - shared declarations of noita_capture's native part (32-bit, see build.bat).
 *
 *   main.c     hooks, hotkeys, logging, per-frame scheduling, exports for Lua
 *   gpu.c      GL loading, state save/restore, the RGB<->NV12 shaders
 *   enc.c      NV12 frames: GPU -> persistently mapped buffers -> ffmpeg's stdin (used by the recorder and by the export)
 *   rec.c      the replay buffer: frame clock, encoded frames in RAM, the game data of every frame
 *   audio.c    FMOD tap and the audio ring
 *   tracks.c   projectiles, enemies, environment and music as separate sound tracks
 *   input.c    SDL_PollEvent hook
 *   dec.c      decoder for the editor and the export
 *   overlay.c  text, hitboxes, labels, projectile trails (replay and export share this code)
 *   damage.c   damage log
 *   editor.c   the replay editor (F5)
 *   export.c   MP4 export
 *   folder.c   where videos are saved
 *   view.c     zoom and auto cam
 *   smooth.c   pictures between two frames, for slow motion (experimental)
 *   name.c     what exported clips are called
 */
#ifndef NC_H
#define NC_H
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <emmintrin.h>
#include <GL/gl.h>
#include <GL/glext.h>

#define EXPORT __declspec(dllexport)
#define BARRIER() __asm__ __volatile__("" ::: "memory")
#define CLAMP(v, a, b) ((v) < (a) ? (a) : (v) > (b) ? (b) : (v))

/* ---- main.c ---- */
extern char g_out[MAX_PATH], g_mod[MAX_PATH];
void   nlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void   nmsg(const char *fmt, ...) __attribute__((format(printf, 1, 2)));     /* shown in the game (GamePrint) and logged */
double now_sec(void);
/* ---- name.c ---- */
void   name_set(const char *pattern);
void   name_new_frame(void);
void   name_make(char *out, size_t n, int seconds);
/* ---- folder.c ---- */
extern HWND g_win;
void   folder_set(const char *u8);                               /* "" = the mod's own folder */
void   folder_get(char *d, size_t n);
void   folder_deliver(const char *path, char *show);             /* call with every finished video; show (MAX_PATH) gets its final name if that changes, or NULL */
void   folder_run(const char *id);                               /* MM-DD-YY_HH-MM-SS, when the run began */
void   folder_by_run(int on);
void   folder_ask(int choose);
const char *folder_picked(void);                                 /* once after a folder was chosen, else NULL */
int    spawn(const char *cmd, const char *cwd, const char *logname, HANDLE *in_w, DWORD in_sz, HANDLE *out_r, DWORD out_sz, DWORD prio, HANDLE *proc);
int    write_all(HANDLE h, const void *p, size_t n);
int    read_all(HANDLE h, void *p, size_t n);
void   ffmpeg_path(char *out, size_t n);
void   close_h(HANDLE *h);
typedef void (__cdecl *PFN_Swap)(void *);
extern PFN_Swap real_swap;
int    window_px(void *win, int *w, int *h);
void   screenshot(void *win, int inside);
extern int64_t g_seed;

/* a pagefile-backed store. Only the piece being copied is mapped, so big buffers cost no address space in the 32-bit game */
typedef struct { HANDLE h; uint64_t size; } Sect;
int    sect_open(Sect *s, uint64_t size);
void   sect_close(Sect *s);
void  *sect_map(const Sect *s, uint64_t off, size_t n, int write, void **view);     /* unmap with UnmapViewOfFile(view) */

/* ---- gpu.c ---- */
#define GLX(X) \
    X(PFNGLGENBUFFERSPROC, GenBuffers) X(PFNGLDELETEBUFFERSPROC, DeleteBuffers) X(PFNGLBINDBUFFERPROC, BindBuffer) \
    X(PFNGLBUFFERDATAPROC, BufferData) X(PFNGLMAPBUFFERRANGEPROC, MapBufferRange) X(PFNGLUNMAPBUFFERPROC, UnmapBuffer) \
    X(PFNGLGENFRAMEBUFFERSPROC, GenFramebuffers) X(PFNGLDELETEFRAMEBUFFERSPROC, DeleteFramebuffers) \
    X(PFNGLBINDFRAMEBUFFERPROC, BindFramebuffer) X(PFNGLFRAMEBUFFERTEXTURE2DPROC, FramebufferTexture2D) \
    X(PFNGLBLITFRAMEBUFFERPROC, BlitFramebuffer) X(PFNGLCHECKFRAMEBUFFERSTATUSPROC, CheckFramebufferStatus) \
    X(PFNGLCREATESHADERPROC, CreateShader) X(PFNGLSHADERSOURCEPROC, ShaderSource) X(PFNGLCOMPILESHADERPROC, CompileShader) \
    X(PFNGLGETSHADERIVPROC, GetShaderiv) X(PFNGLGETSHADERINFOLOGPROC, GetShaderInfoLog) X(PFNGLDELETESHADERPROC, DeleteShader) \
    X(PFNGLCREATEPROGRAMPROC, CreateProgram) X(PFNGLATTACHSHADERPROC, AttachShader) X(PFNGLLINKPROGRAMPROC, LinkProgram) \
    X(PFNGLGETPROGRAMIVPROC, GetProgramiv) X(PFNGLUSEPROGRAMPROC, UseProgram) X(PFNGLGETUNIFORMLOCATIONPROC, GetUniformLocation) \
    X(PFNGLUNIFORM1IPROC, Uniform1i) X(PFNGLUNIFORM1FPROC, Uniform1f) X(PFNGLUNIFORM2FPROC, Uniform2f) X(PFNGLUNIFORM4FPROC, Uniform4f) \
    X(PFNGLBINDVERTEXARRAYPROC, BindVertexArray) X(PFNGLACTIVETEXTUREPROC, ActiveTexture)
#define X(t, n) extern t x##n;
GLX(X)
#undef X
extern PFNGLBUFFERSTORAGEPROC xBufferStorage;                    /* optional: GL 4.4 */
void   camera_hook(void);                                        /* camera.c */
int    gpu_load(void);                                           /* needs the game's context; 1 = everything is there */
void   gpu_enter(int fresh);                                     /* save the game's GL state; fresh = query it now instead of using the cache */
void   gpu_leave(void);
void   gpu_2d(int w, int h);                                     /* pixel coordinates, top-left origin, alpha blending */
extern int g_vh;                                                 /* height of the viewport. Never asked from the driver: after many such questions (an export) it gives up its own thread for good, and Noita gets slower */
extern double g_ask_ms;                                          /* how long the driver took to answer; 0: nothing was asked */
int  bound_get(GLint *prog, GLint *vao, GLint *draw, GLint *read);
void bound_set(GLint prog, GLint vao, GLint draw, GLint read);
void   gpu_2d_end(void);
void   gpu_upload(int w, int h, const void *px);
void   b_begin(void); void b_end(void); void b_color(float r, float g, float b, float a); void b_vert(float x, float y);    /* quads */
GLuint gpu_tex(GLint ifmt, int w, int h, GLenum fmt, int linear, const void *px);
GLuint gpu_fbo(GLuint tex);
GLuint gpu_program(const char *fragment_shader);
void   gpu_pass(GLuint fbo, int w, int h);
void   gpu_to_nv12(GLuint src, int sw, int sh, int dw, int dh, int mark);    /* draws into the bound (dw) x (dh*3/2+2) target */
int    gpu_has_compute(void);
void   gpu_to_nv12_buffer(GLuint src, int sw, int sh, int dw, int dh, int mark, GLuint tmp, GLuint dst);
void   gpu_draw_nv12(GLuint tex, int vw, int vh, float x0, float y0, float x1, float y1);

/* ---- enc.c ---- */
#define ENC_SLOTS 8
typedef struct { int slot; uint8_t mark; int64_t idx; } EncJob;
typedef struct Enc {
    int      w, h, fps, gl_ok, persistent;
    size_t   bytes;                                              /* one NV12 frame */
    GLuint   tex, fbo, pbo[ENC_SLOTS];
    uint8_t *map[ENC_SLOTS];
    int      age[ENC_SLOTS];                                     /* only without persistent mapping: frames since the read was started */
    volatile LONG busy[ENC_SLOTS];
    EncJob   q[ENC_SLOTS], pend[ENC_SLOTS];
    volatile LONG qh, qt;
    int      npend;
    unsigned nmark;
    HANDLE   ev, thread, in_w, out_r, proc;
    volatile LONG stop, dead;
    void   (*on_frame)(struct Enc *, const uint8_t *nv12, int64_t idx);      /* writer thread */
    GLuint tmp;                                                  /* the compute shader writes here */
} Enc;
extern volatile LONG g_encoder;                                  /* index into the encoder table, -1 = not probed yet */
void   enc_probe(void);
int    enc_open(Enc *e, int w, int h, int fps, const char *more_in, const char *codec, const char *out, const char *logname, int want_stdout);
int    enc_gl_open(Enc *e);
void   enc_gl_close(Enc *e);
int    enc_has_slot(Enc *e);
void   enc_submit(Enc *e, GLuint src, int sw, int sh, int64_t idx); /* needs gpu_enter */
void   enc_poll(Enc *e, int all);
void   enc_finish(Enc *e);                                       /* no more frames: closes ffmpeg's stdin once everything is written */
int    enc_done(Enc *e);
void   enc_close(Enc *e);
void   enc_live_args(char *out, size_t n, int fps);
void   enc_file_args(char *out, size_t n, int fps);

/* ---- game data of one frame, filled in by Lua (hitbox.lua has the same struct) ---- */
#define MAX_ENT 2048
#define MAX_BOX 2048
enum { K_PLAYER, K_ENEMY, K_PROJ_ENEMY, K_PROJ_PLAYER };
typedef struct { uint32_t eid, born; float x, y; uint16_t label; uint8_t kind, nbox; uint32_t owner; } NcEnt;
typedef struct { float x0, y0, x1, y1; } NcBox;                   /* world coordinates */
typedef struct { uint32_t seq; float cx, cy, cw, ch; int n_ent, n_box; } NcHead;
typedef struct { NcHead h; float lua_ms; NcEnt ent[MAX_ENT]; NcBox box[MAX_BOX]; } NcLive;
extern NcLive g_live;
#define REC_DATA_MAX (sizeof(NcHead) + sizeof(NcEnt) * MAX_ENT + sizeof(NcBox) * MAX_BOX)

void camera_new_frame(void);
void camera_apply(NcHead *h);

/* ---- rec.c ---- */
#define KEEP_SEC 24
#define THUMB_W  96
#define THUMB_H  54
#define VF_RING  4096
typedef struct {
    uint64_t off, rec;                                           /* where the encoded frame / its game data are (monotonic positions) */
    uint32_t len, rec_len, apos, seq;                            /* apos: where its sound starts; seq: game frame */
    uint16_t sw, sh;                                             /* size of the game window in that frame */
    uint8_t  key, has_audio;                                /* has_audio: bit 0 the main sound, bit 1 the separate tracks */
} VFrame;
typedef struct { const char *id; int w, h, fps, mbit, mb; int output; } Mode;
extern const Mode *g_mode;
extern VFrame g_vf[VF_RING];
extern volatile LONG g_nsub, g_nenc;
extern int  g_rec_on;
void   rec_want(int on);
void   rec_set_mode(const char *id);
void   rec_frame(void *win, double t);
void   rec_submit_game_data(void);
void   rec_file_toggle(void);
int    rec_file_active(void);
void   rec_drain(void);                                          /* waits until everything submitted has been encoded */
LONG   rec_oldest(void);                                         /* first frame that can still be decoded (a key frame) */
int    rec_read_au(LONG idx, uint8_t **buf, size_t *cap);        /* returns the length, 0 = gone */
int   rec_game_data(LONG idx, void *buf);                        /* copies a frame's game data (at most REC_DATA_MAX bytes); 0: none */
const uint8_t *rec_thumb(LONG sec);
void   rec_perf(char *out, size_t n);
void   rec_status(char *out, size_t n);
extern double g_cap_ms;

/* ---- audio.c ---- */
extern int aud_rate;
extern volatile LONG aud_on;
void     audio_want(int on);                                     /* keep the tap attached */
void     audio_tick(uint32_t pos);                               /* a tick of the video begins; pos: where its sound starts */
uint32_t audio_final(void);
void     audio_flush(void);
int      audio_attached(void);
void     audio_read(int track, uint32_t pos, int16_t *dst, int frames);   /* silence for what is no longer / not yet there */
void    *audio_proc(HMODULE m, const char *name);
void    *audio_make_dsp(void *core, void *read);
#define AUD_RING (1u << 21)                                      /* stereo frames: 43 s at 48 kHz, 8 MB */
void     audio_pause_game(int on);
extern void *g_real_studio_update;
int __stdcall hook_studio_update(void *self);

/* ---- tracks.c ---- */
enum { TR_MAIN, TR_PROJ, TR_ENEMY, TR_ENV, TR_MUSIC, TR_N };
extern const char *const g_tr_name[TR_N];
extern void *g_real_event_start;
int  __stdcall hook_event_start(void *inst);
void tracks_tick(void *studio, void *core);
int  tracks_alloc(void);
extern void *g_real_event_stop;
int  __stdcall hook_event_stop(void *inst, int mode);
void tracks_block(const float *mix, unsigned n, int ch);
int  tracks_on(void);
void tracks_enable(int on);

/* ---- input.c ---- */
enum { SC_E = 8, SC_K = 14, SC_M = 16, SC_N = 17, SC_ENTER = 40, SC_ESC = 41, SC_TAB = 43, SC_SPACE = 44, SC_F5 = 62, SC_F6 = 63, SC_F8 = 65, SC_F9 = 66,
       SC_F10 = 67, SC_RIGHT = 79, SC_LEFT = 80 };
typedef int (__cdecl *PFN_Poll)(void *);
extern PFN_Poll real_poll;
extern uint8_t  in_down[512];
extern float    in_x, in_y;                                      /* drawable pixels */
extern float    in_sx, in_sy;
int __cdecl hook_poll(void *ev);
int  in_key(int sc);                                             /* was it pressed since the last call */
int  in_click(void);
extern int in_held;                                              /* left mouse button */
int  in_wheel(void);
void in_editor_begin(void);
int  in_editor_pump(void);                                       /* 0 = the window is closing */
void in_editor_end(void);
void in_press(int sc, double delay);

/* ---- dec.c ---- */
#define DEC_SLOTS 48
#define DEC_FED   64
typedef struct { LONG gen, idx; int want; LONG pos; } DecFed;          /* pos: position in playing order, counting on from lap to lap */
typedef struct { LONG idx; } DecSlot;                            /* frame number, -1 = empty */
typedef struct Dec {
    int      w, h, nslots, one_shot;
    size_t   bytes;
    HANDLE   proc, in_w, out_r, t_feed, t_read;
    Sect     mem;
    CRITICAL_SECTION cs;
    volatile LONG quit, eof, gen;
    DecFed   fed[DEC_FED];
    volatile LONG fh, ft;
    DecSlot  slot[DEC_SLOTS];
    LONG     head;                                               /* frame on screen */
    LONG     headpos, lap;                                       /* its position in playing order; laps the feeder has begun */
    int      paused;
    LONG     cur, from, end, loop_a;                             /* feeder: next frame, first wanted, last+1, loop start (-1: stop at end) */
} Dec;
int   dec_open(Dec *d, int w, int h, int slots, int one_shot);
void  dec_close(Dec *d);
void  dec_seek(Dec *d, LONG from, LONG end, LONG loop_a);
void  dec_goto(Dec *d, LONG f);
int   dec_upload(Dec *d, LONG idx, GLuint tex);                  /* 1 = frame idx is in the texture now and is the frame on screen */
int   dec_step(Dec *d, LONG idx, GLuint tex);                    /* the same for a step to a frame beside the one on screen */
int   dec_peek(Dec *d, LONG idx, GLuint tex);                    /* the same for a frame that is only looked at */
int   dec_has(Dec *d, LONG idx);
int    dec_idle(Dec *d);

/* ---- overlay.c ---- */
enum { CAT_ENTITY, CAT_ENTITY_LABEL, CAT_PROJ_ENEMY, CAT_PROJ_PLAYER, CAT_PROJ_LABEL, CAT_TRAIL, CAT_N };
extern int g_cat[CAT_N], g_show;                                /* what is drawn now; the settings, one bit each: what a replay starts with */
void cat_reset(void);
extern const char *const g_cat_name[CAT_N];
extern float g_dim;                                              /* brightness of the interface */
void  font_size(const char *s, float u, float *w, float *h);
float font_draw(const char *s, float x, float y, float u, float r, float g, float b, float a);
void  ui_text(const char *s, float x, float y, float u, float r, float g, float b);
void  ui_rect(float x0, float y0, float x1, float y1, float r, float g, float b, float a);
void  ui_frame(float x0, float y0, float x1, float y1, float t, float r, float g, float b, float a);
void  ui_image(GLuint tex, float x0, float y0, float x1, float y1, float c);
extern uint32_t g_marked;                                        /* the enemy chosen for the auto cam, drawn in yellow */
void  overlay_clip(float x, float y, float w, float h, float zoom);       /* only this part of the target; zoom: lines and text keep their size */
void  overlay_area(LONG idx, float *x, float *y, float *w, float *h);     /* from the whole picture to the part the game drew */
int   overlay_between(LONG idx, float frac, uint32_t *out);
void  overlay_draw(LONG idx, float frac, float x, float y, float w, float h);

/* ---- view.c ---- */
#define ZOOM_MAX 12.0f
typedef struct { float x, y, z; } ZView;                         /* the middle of what is seen, in parts of the picture; zoom 1 = all of it */
ZView view_clamp(ZView v);
void  view_draw(GLuint mid, GLuint nv12, int tw, int th, LONG idx, float frac, float x, float y, float w, float h, ZView v);
enum { CAM_HIT, CAM_MINA, CAM_SHOTS, CAM_MINA_SHOT, CAM_ENEMY, CAM_ENEMY_SHOT, CAM_MODES };
extern const char *const g_cam_name[CAM_MODES];
typedef struct { float *x, *y, *w, z; LONG from, n, go; } Cam;   /* per frame: where to look (world), how much (0 .. 1); z: zoom; go: where the shot begins */
int   cam_build(Cam *c, int mode, uint32_t enemy, LONG first, LONG last);    /* 0: nothing to follow in these frames */
int   cam_aim(LONG idx, ZView v, float *x, float *y);            /* tests: where an enemy that shoots is on the screen */
uint32_t cam_pick(LONG idx, ZView v, float x, float y);          /* the enemy at x, y (parts of the visible picture), or 0 */
void  cam_free(Cam *c);
ZView cam_at(const Cam *c, LONG idx, float frac, ZView base);

/* ---- smooth.c ---- */
extern int g_smooth;                                             /* the setting */
int    smooth_open(int w, int h);
GLuint smooth_make(GLuint a, GLuint b, LONG idx, float frac);    /* NV12 textures of idx and idx + 1; returns an RGB picture (bottom-up) or 0 */
void   smooth_draw(GLuint tex, float x0, float y0, float x1, float y1);
int    smooth_bad(void);                                         /* this graphics card cannot do it */
void   smooth_new_clip(void);
void   smooth_test(LONG first, LONG last);

/* ---- damage.c ---- */
void  damage_event(const char *key, const char *name, double hp, int eid);
void  damage_hit(int proj, int fatal);                           /* belongs to the next damage_event */
typedef struct { LONG idx; int eid, proj, fatal; float hp; } Hit;
int   damage_list(LONG first, LONG last, Hit *out, int max);
void  damage_clear(void);
void  damage_panel(float S, LONG first, LONG last, LONG now, float mx, float my, int click, LONG *jump);

/* ---- editor.c / export.c ---- */
void  editor_run(void *win);
enum { EXP_IDLE, EXP_RUN, EXP_OK, EXP_FAIL };
extern int  exp_state;
extern char exp_name[MAX_PATH];
int   exp_percent(void);
void  exp_start(LONG a, LONG b, double speed, int smooth, ZView zoom, const Cam *cam);                                 /* frames [a, b) */
void  exp_pump(double budget_s);
void  exp_abort(void);
int16_t *clip_audio(LONG a, LONG b, unsigned tracks, int *frames);   /* the sound of video frames [a, b), the chosen tracks (bit TR_...) mixed; free() it; NULL = none */
int   clip_has_tracks(LONG a, LONG b);
#endif
