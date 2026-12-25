/* main.c - loading, hooks, hotkeys, logging, exports for Lua. */
#include "nc.h"
#include <shellapi.h>

char g_out[MAX_PATH], g_mod[MAX_PATH];
PFN_Swap real_swap;
int64_t g_seed;
static HMODULE self;
static void (__cdecl *sdl_drawable)(void *, int *, int *);
static volatile LONG shot;

/* ------------------------------------------------------------------ log: written by a thread of its own, never by the game's */
static CRITICAL_SECTION log_cs;
static char log_path[MAX_PATH], log_buf[1 << 16];
static int log_n, log_ready;
static char msg_q[8][256];
static int msg_h, msg_n;

static void log_flush(void)
{
    static char out[sizeof log_buf];
    int n;
    FILE *f;
    EnterCriticalSection(&log_cs);
    n = log_n; memcpy(out, log_buf, (size_t)n); log_n = 0;
    LeaveCriticalSection(&log_cs);
    if (n && (f = fopen(log_path, "ab"))) { fwrite(out, 1, (size_t)n, f); fclose(f); }
}
static DWORD WINAPI log_main(LPVOID unused) { (void)unused; for (;;) { Sleep(300); log_flush(); } return 0; }
static void vlog(const char *fmt, va_list ap)
{
    char s[2600];
    SYSTEMTIME t;
    int n;
    if (!log_ready) return;
    GetLocalTime(&t);
    n = snprintf(s, sizeof s, "[%02d:%02d:%02d.%03d] ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    n += vsnprintf(s + n, sizeof s - (size_t)n - 2u, fmt, ap);
    if (n > (int)sizeof s - 3) n = (int)sizeof s - 3;
    s[n++] = '\n';
    EnterCriticalSection(&log_cs);
    if (log_n + n <= (int)sizeof log_buf) { memcpy(log_buf + log_n, s, (size_t)n); log_n += n; }
    LeaveCriticalSection(&log_cs);
}
void nlog(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vlog(fmt, ap); va_end(ap); }
void nmsg(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt); vlog(fmt, ap); va_end(ap);
    if (!log_ready) return;
    EnterCriticalSection(&log_cs);
    if (msg_n < 8) { va_start(ap, fmt); vsnprintf(msg_q[(msg_h + msg_n++) & 7], sizeof msg_q[0], fmt, ap); va_end(ap); }
    LeaveCriticalSection(&log_cs);
}

static LONG WINAPI on_crash(EXCEPTION_POINTERS *e)               /* only faults inside this DLL */
{
    DWORD_PTR at = (DWORD_PTR)e->ExceptionRecord->ExceptionAddress, base = (DWORD_PTR)self;
    static LONG once;
    if (e->ExceptionRecord->ExceptionCode >= 0xC0000000u && at >= base && at < base + ((IMAGE_NT_HEADERS *)((BYTE *)self + ((IMAGE_DOS_HEADER *)self)->e_lfanew))->OptionalHeader.SizeOfImage && !InterlockedExchange(&once, 1)) {
        nlog("CRASH: 0x%08lX at capture.dll+0x%lX", (unsigned long)e->ExceptionRecord->ExceptionCode, (unsigned long)(at - base));
        log_flush();
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

/* ------------------------------------------------------------------ helpers */
double now_sec(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
}
void close_h(HANDLE *h) { if (*h) CloseHandle(*h); *h = NULL; }
int write_all(HANDLE h, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    while (n) { DWORD w = 0; if (!WriteFile(h, b, (DWORD)n, &w, NULL) || !w) return 0; b += w; n -= w; }
    return 1;
}
int read_all(HANDLE h, void *p, size_t n)
{
    uint8_t *b = (uint8_t *)p;
    while (n) { DWORD r = 0; if (!ReadFile(h, b, (DWORD)n, &r, NULL) || !r) return 0; b += r; n -= r; }
    return 1;
}
void ffmpeg_path(char *out, size_t n)
{
    snprintf(out, n, "%s\\ffmpeg.exe", g_mod);
    if (GetFileAttributesA(out) == INVALID_FILE_ATTRIBUTES) snprintf(out, n, "ffmpeg.exe");
}

/* starts a hidden process. Only its own pipe ends are inherited (handle list), so a pipe closes when its owner closes it. */
int spawn(const char *cmd_in, const char *cwd, const char *logname, HANDLE *in_w, DWORD in_sz, HANDLE *out_r, DWORD out_sz, DWORD prio, HANDLE *proc)
{
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    STARTUPINFOEXA si;
    PROCESS_INFORMATION pi;
    HANDLE in = NULL, out = NULL, err, list[3];
    char path[MAX_PATH], *cmd = _strdup(cmd_in);
    SIZE_T an = 0;
    int n = 0, ok = 0;
    memset(&si, 0, sizeof si);
    if (in_w && CreatePipe(&in, in_w, &sa, in_sz)) SetHandleInformation(*in_w, HANDLE_FLAG_INHERIT, 0);
    else in = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    if (out_r && CreatePipe(out_r, &out, &sa, out_sz)) SetHandleInformation(*out_r, HANDLE_FLAG_INHERIT, 0);
    else out = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, NULL);
    snprintf(path, sizeof path, "%.200s\\%.55s", g_out, logname ? logname : "");
    err = CreateFileA(logname ? path : "NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, logname ? CREATE_ALWAYS : OPEN_EXISTING, 0, NULL);
    if (in && in != INVALID_HANDLE_VALUE) list[n++] = in;
    if (out && out != INVALID_HANDLE_VALUE) list[n++] = out;
    if (err != INVALID_HANDLE_VALUE) list[n++] = err;
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in; si.StartupInfo.hStdOutput = out; si.StartupInfo.hStdError = err;
    InitializeProcThreadAttributeList(NULL, 1, 0, &an);
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)malloc(an);
    if (cmd && si.lpAttributeList && InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &an)) {
        UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, (SIZE_T)n * sizeof(HANDLE), NULL, NULL);
        ok = CreateProcessA(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | prio, NULL, cwd, &si.StartupInfo, &pi);
        if (!ok) nlog("cannot start (%lu): %s", GetLastError(), cmd_in);
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }
    free(si.lpAttributeList); free(cmd);
    while (n) CloseHandle(list[--n]);
    if (!ok) { if (in_w) close_h(in_w); if (out_r) close_h(out_r); return 0; }
    CloseHandle(pi.hThread);
    *proc = pi.hProcess;
    return 1;
}

int sect_open(Sect *s, uint64_t size)
{
    s->h = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, (DWORD)(size >> 32), (DWORD)size, NULL);
    s->size = s->h ? size : 0;
    if (!s->h) nlog("no memory for %u MB", (unsigned)(size >> 20));
    return s->h != NULL;
}
void sect_close(Sect *s) { close_h(&s->h); s->size = 0; }
void *sect_map(const Sect *s, uint64_t off, size_t n, int write, void **view)
{
    uint64_t a = off & ~(uint64_t)0xFFFF;                        /* views start at 64 KB boundaries */
    *view = MapViewOfFile(s->h, write ? FILE_MAP_WRITE : FILE_MAP_READ, (DWORD)(a >> 32), (DWORD)a, n + (size_t)(off - a));
    return *view ? (uint8_t *)*view + (size_t)(off - a) : NULL;
}

int window_px(void *win, int *w, int *h) { *w = *h = 0; if (sdl_drawable) sdl_drawable(win, w, h); return *w > 0 && *h > 0; }

/* ------------------------------------------------------------------ screenshot (F9) */
typedef struct { int w, h; uint8_t px[1]; } Shot;
static DWORD WINAPI shot_main(LPVOID arg)
{
    Shot *s = (Shot *)arg;
    SYSTEMTIME t;
    char p[MAX_PATH + 64];
    BITMAPFILEHEADER f = { 0x4D42, 0, 0, 0, 54 };
    BITMAPINFOHEADER b = { 40, 0, 0, 1, 32, 0, 0, 0, 0, 0, 0 };
    DWORD n = (DWORD)s->w * (DWORD)s->h * 4u;
    FILE *o;
    GetLocalTime(&t);
    snprintf(p, sizeof p, "%s\\shot_%04d-%02d-%02d_%02d-%02d-%02d-%03d.bmp", g_out, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    f.bfSize = 54u + n; b.biWidth = s->w; b.biHeight = s->h; b.biSizeImage = n;
    if ((o = fopen(p, "wb"))) { fwrite(&f, 1, 14, o); fwrite(&b, 1, 40, o); fwrite(s->px, 1, n, o); fclose(o); nmsg("screenshot saved: %s", strrchr(p, '\\') + 1); }
    else nmsg("cannot write to %s", g_out);
    free(s);
    return 0;
}
void screenshot(void *win, int inside)                           /* inside: between gpu_enter and gpu_leave already */
{
    int w, h;
    Shot *s;
    if (!gpu_load() || !window_px(win, &w, &h) || !(s = (Shot *)malloc(sizeof(Shot) + (size_t)w * (size_t)h * 4u))) return;
    if (!inside) gpu_enter(1);
    xBindFramebuffer(GL_READ_FRAMEBUFFER, 0); xBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    s->w = w; s->h = h;
    glReadPixels(0, 0, w, h, GL_BGRA, GL_UNSIGNED_BYTE, s->px);
    if (!inside) gpu_leave();
    CloseHandle(CreateThread(NULL, 0, shot_main, s, 0, NULL));
}

/* ------------------------------------------------------------------ once per frame */
static double lua_sum, lua_max;
static void perf(double t, double rec_ms)
{
    static double ask;
    static double last, start, sum, worst, c_sum, c_max, prev_rec;
    static int n, slow, by_us;
    double dt = (t - last) * 1000.0, own = prev_rec + g_live.lua_ms;    /* dt contains the previous capture */
    char r[200];
    last = t; prev_rec = rec_ms;
    if (dt > 500.0) return;                                      /* the editor, a loading screen */
    if (!n) start = t;
    n++; sum += dt; c_sum += rec_ms;
    if (dt > worst) worst = dt;
    if (g_ask_ms > ask) ask = g_ask_ms;
    g_ask_ms = 0.0;
    if (rec_ms > c_max) c_max = rec_ms;
    if (dt > 20.0) { slow++; if (dt - own <= 20.0) by_us++; }
    if (t - start < 10.0) return;
    rec_perf(r, sizeof r);
    nlog("perf: %.1f fps, worst frame %.1f ms, %d of %d over 20 ms (%d because of this mod) | capture %.3f ms (worst %.2f) | lua %.3f ms (worst %.2f) | driver %.3f | %s",
         1000.0 * n / sum, worst, slow, n, by_us, c_sum / n, c_max, lua_sum / n, lua_max, ask, r);
    n = slow = by_us = 0; sum = worst = c_sum = c_max = lua_sum = lua_max = ask = 0.0;
}

static void __cdecl hook_swap(void *win)
{
    double t = now_sec(), t1;
#ifdef NC_DUMP
    if (getenv("NC_RAMP")) {                                     /* more and more questions, until the driver gives up its thread */
        static int k, gone; int i, m = ++k < 600 ? 0 : (k - 600) / 200 * 4; GLint v; double q = now_sec();
        for (i = 0; i < m; i++) glGetIntegerv(GL_CURRENT_PROGRAM, &v);
        q = (now_sec() - q) * 1000.0;
        gone = m && q < 0.03 ? gone + 1 : 0;
        if (gone == 60) nlog("ramp: gave up at %d questions a frame, frame %d", m, k);
        if (k % 200 == 0) nlog("ramp: %d a frame, %.3f ms", m, q);
    }
    { static int k; if (getenv("NC_PROBE") && ++k % 60 == 0) { GLint v; double a = now_sec(); glGetIntegerv(GL_CURRENT_PROGRAM, &v); g_ask_ms = (now_sec() - a) * 1000.0; } }
#endif
    if (!g_win) g_win = WindowFromDC(wglGetCurrentDC());
    if (InterlockedExchange(&shot, 0)) screenshot(win, 0);
    if (in_key(SC_F9)) screenshot(win, 0);
    if (in_key(SC_F6)) rec_want(-1);
    if (in_key(SC_F10)) rec_file_toggle();
    if (in_key(SC_F8)) { char s[240]; rec_status(s, sizeof s); nmsg("%s", s); }
    rec_frame(win, t);
    t1 = now_sec();
    perf(t, (t1 - t) * 1000.0);
    if (in_key(SC_F5)) editor_run(win);
    real_swap(win);
}

/* ------------------------------------------------------------------ hooks: noita.exe's import table */
static void *patch_import(const char *dll, const char *func, void *repl)
{
    BYTE *base = (BYTE *)GetModuleHandleA(NULL);
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; d->Name; d++) {
        IMAGE_THUNK_DATA *nm = (IMAGE_THUNK_DATA *)(base + (d->OriginalFirstThunk ? d->OriginalFirstThunk : d->FirstThunk)), *at = (IMAGE_THUNK_DATA *)(base + d->FirstThunk);
        if (_stricmp((char *)(base + d->Name), dll)) continue;
        for (; nm->u1.AddressOfData; nm++, at++) {
            DWORD old;
            void *was;
            if (IMAGE_SNAP_BY_ORDINAL(nm->u1.Ordinal) || strcmp((char *)((IMAGE_IMPORT_BY_NAME *)(base + nm->u1.AddressOfData))->Name, func)) continue;
            if (!VirtualProtect(&at->u1.Function, sizeof(void *), PAGE_READWRITE, &old)) return NULL;
            was = (void *)at->u1.Function;
            at->u1.Function = (DWORD_PTR)repl;
            VirtualProtect(&at->u1.Function, sizeof(void *), old, &old);
            return was;
        }
    }
    nlog("hook: %s is not imported from %s", func, dll);
    return NULL;
}

/* ------------------------------------------------------------------ exports */
EXPORT int cap_init(const char *mod_dir)                         /* called for every new game; hooks are installed once */
{
    static int done;
    HMODULE sdl = GetModuleHandleA("SDL2.dll");
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (done) return done;
    done = -1;
    InitializeCriticalSection(&log_cs);
    GetFullPathNameA(mod_dir, MAX_PATH, g_mod, NULL);
    snprintf(g_out, sizeof g_out, "%.240s\\out", g_mod);
    CreateDirectoryA(g_out, NULL);
    snprintf(log_path, sizeof log_path, "%.240s\\capture_log.txt", g_out);
    if (GetFileAttributesExA(log_path, GetFileExInfoStandard, &fa) && fa.nFileSizeLow > 1u << 20) DeleteFileA(log_path);
    log_ready = 1;
    nlog("---- noita_capture, built %s %s", __DATE__, __TIME__);
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&cap_init, &self);   /* Lua may unload its library; the hooks must stay valid */
    AddVectoredExceptionHandler(0, on_crash);
    CloseHandle(CreateThread(NULL, 0, log_main, NULL, 0, NULL));
    if (sdl) *(void **)&sdl_drawable = (void *)GetProcAddress(sdl, "SDL_GL_GetDrawableSize");
    *(void **)&real_poll = patch_import("SDL2.dll", "SDL_PollEvent", (void *)hook_poll);
    g_real_studio_update = patch_import("fmodstudio.dll", "?update@System@Studio@FMOD@@QAG?AW4FMOD_RESULT@@XZ", (void *)hook_studio_update);
    g_real_event_start = patch_import("fmodstudio.dll", "?start@EventInstance@Studio@FMOD@@QAG?AW4FMOD_RESULT@@XZ", (void *)hook_event_start);
    g_real_event_stop = patch_import("fmodstudio.dll", "?stop@EventInstance@Studio@FMOD@@QAG?AW4FMOD_RESULT@@W4FMOD_STUDIO_STOP_MODE@@@Z", (void *)hook_event_stop);
    *(void **)&real_swap = patch_import("SDL2.dll", "SDL_GL_SwapWindow", (void *)hook_swap);
    if (real_swap && real_poll) done = 1;
    return done;
}
EXPORT NcLive *cap_live(void) { return &g_live; }
EXPORT const char *cap_submit(void)                              /* the frame's data is complete; returns a message to show, or NULL */
{
    static char m[256];
    rec_submit_game_data();
    name_new_frame();
    lua_sum += g_live.lua_ms;
    if (g_live.lua_ms > lua_max) lua_max = g_live.lua_ms;
    if (!msg_n) return NULL;
    EnterCriticalSection(&log_cs);
    strcpy(m, msg_q[msg_h]); msg_h = (msg_h + 1) & 7; msg_n--;
    LeaveCriticalSection(&log_cs);
    return m;
}
EXPORT double cap_now(void) { return now_sec(); }
EXPORT void cap_mode(const char *id) { rec_set_mode(id); }
EXPORT void cap_tracks(int on) { tracks_enable(on); }
EXPORT void cap_save_dir(const char *utf8) { folder_set(utf8); }
EXPORT void cap_file_name(const char *pattern) { name_set(pattern); }
EXPORT void cap_run(const char *id) { folder_run(id); }
EXPORT void cap_by_run(int on) { folder_by_run(on); }
EXPORT void cap_smooth(int on) { g_smooth = on; }
EXPORT void cap_show(int bits) { g_show = bits; }
EXPORT void cap_folder(int choose) { folder_ask(choose); }
EXPORT const char *cap_folder_picked(void) { return folder_picked(); }
EXPORT void cap_buffer(int on) { rec_want(on); }
EXPORT void cap_hit(int proj, int fatal) { damage_hit(proj, fatal); }      /* more about the next cap_damage */
EXPORT void cap_damage(const char *key, const char *name, double hp, int eid) { damage_event(key, name, hp, eid); }
EXPORT void cap_seed(double seed) { g_seed = (int64_t)seed; }
EXPORT void cap_log(const char *s) { nlog("lua: %s", s); }
EXPORT void cap_press(int scancode, double delay) { in_press(scancode, delay); }
