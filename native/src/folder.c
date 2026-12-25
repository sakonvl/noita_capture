/* folder.c - where videos are saved. The mod settings page cannot open windows, so it asks through init.lua (pause menu): Explorer and
 * the Windows folder dialog run on a thread of their own, the game goes on drawing. Paths come and go as UTF-8. */
#define COBJMACROS
#include "nc.h"
#include <shellapi.h>
#include <shlobj.h>
static const GUID clsid_dlg = { 0xDC1C5A9C, 0xE88A, 0x4DDE, { 0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7 } };       /* FileOpenDialog */
static const GUID iid_dlg = { 0xD57C7288, 0xD4AD, 0x4768, { 0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60 } };         /* IFileOpenDialog */
static const GUID iid_item = { 0x43826D1E, 0xE718, 0x42EE, { 0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE } };        /* IShellItem */

static char dir_u8[MAX_PATH * 3], dir_a[MAX_PATH];               /* "" = out/clips of the mod; dir_a: as the C library and ffmpeg's command line need it */
static wchar_t dir_w[MAX_PATH];                                  /* the chosen folder; if dir_a is empty, videos are finished in out/clips and then moved here */
static char picked[MAX_PATH * 3];
static volatile LONG open_n, have_pick;
static SRWLOCK lock = SRWLOCK_INIT;
HWND g_win;

static int to_ansi(const wchar_t *w, char *a)                    /* 0: the path has characters that this Windows' code page lacks */
{
    BOOL bad = FALSE;
    const int u8 = GetACP() == CP_UTF8;
    return WideCharToMultiByte(CP_ACP, u8 ? 0 : WC_NO_BEST_FIT_CHARS, w, -1, a, MAX_PATH, NULL, u8 ? NULL : &bad) > 0 && !bad && strlen(a) <= 180;
}
static int usable(const wchar_t *w, char *a)
{
    wchar_t s[MAX_PATH];
    DWORD n;
    if (to_ansi(w, a)) return 1;
    n = GetShortPathNameW(w, s, MAX_PATH);
    return n > 0 && n < MAX_PATH && to_ansi(s, a);
}
void folder_set(const char *u8)
{
    wchar_t w[MAX_PATH] = L"";
    char a[MAX_PATH] = "";
    if (!u8 || strlen(u8) >= sizeof dir_u8 || !strcmp(u8, dir_u8)) return;
    strcpy(dir_u8, u8);
    if (*u8 && !MultiByteToWideChar(CP_UTF8, 0, u8, -1, w, MAX_PATH)) { w[0] = 0; nmsg("this folder cannot be used, videos go to the mod's own folder"); }
    if (*w && !usable(w, a)) a[0] = 0;
    AcquireSRWLockExclusive(&lock); strcpy(dir_a, a); wcscpy(dir_w, w); ReleaseSRWLockExclusive(&lock);
    nlog("videos: %s", *a ? a : *w ? "a folder that finished videos are moved to" : "the mod's own folder");
}
static int writable_w(const wchar_t *d)
{
    wchar_t p[MAX_PATH];
    if (GetFileAttributesW(d) == INVALID_FILE_ATTRIBUTES) SHCreateDirectoryExW(NULL, d, NULL);
    if (!GetTempFileNameW(d, L"nc", 0, p)) return 0;
    DeleteFileW(p);
    return 1;
}

/* ---- one folder per run ----
 * Every video is finished in the videos folder itself. out/runs.txt remembers which run it belongs to, one line each:
 *   run <tab> L <tab> path      a video that lies loose in the videos folder
 *   run <tab> D <tab> path      the run's own folder
 * The first video of a run stays loose. When the second one is finished, the run gets its folder and both go in. */
#define LOOSE_MAX 64
static char run_id[64];                                          /* the date and time the run began; empty: not known */
static volatile LONG by_run;
static SRWLOCK move_lock = SRWLOCK_INIT;                         /* one video at a time */
typedef struct { char *path, *show; char run[64]; int64_t seed; } Job;

static int exists(const wchar_t *p, int dir)
{
    const DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY) == !dir;
}
/* moves src into dir under its own name, or name_2, name_3... if that is taken; dst gets the new path */
static int move_into(const wchar_t *src, const wchar_t *dir, wchar_t *dst)
{
    const wchar_t *name = wcsrchr(src, L'\\') + 1, *dot = wcsrchr(name, L'.');
    const int room = 250 - (int)wcslen(dir), len = dot ? (int)(dot - name) : (int)wcslen(name);
    int n;
    if (room < 10) return 0;
    for (n = 1; n < 1000; n++) {
        wchar_t num[16] = L"";
        if (n > 1) _snwprintf(num, 16, L"_%d", n);
        _snwprintf(dst, MAX_PATH, L"%ls\\%.*ls%ls%ls", dir, len < room - 8 ? len : room - 8, name, num, dot ? dot : L"");
        dst[MAX_PATH - 1] = 0;
        if (MoveFileExW(src, dst, MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)) return 1;
        if (GetLastError() != ERROR_ALREADY_EXISTS && GetLastError() != ERROR_FILE_EXISTS) return 0;
    }
    return 0;
}
static void remember(const char *run, char kind, const wchar_t *path)
{
    char f[MAX_PATH + 16], u[MAX_PATH * 3];
    FILE *o;
    snprintf(f, sizeof f, "%s\\runs.txt", g_out);
    if (!WideCharToMultiByte(CP_UTF8, 0, path, -1, u, sizeof u, NULL, NULL) || !(o = fopen(f, "ab"))) return;
    fprintf(o, "%s\t%c\t%s\n", run, kind, u);
    fclose(o);
}
/* the run's loose videos in base that still exist, without the new one (an earlier one may have had its name), and its folder there ("" if it has none) */
static int recall(const char *run, const wchar_t *src, const wchar_t *base, wchar_t (*loose)[MAX_PATH], wchar_t *dir)
{
    char f[MAX_PATH + 16], s[MAX_PATH * 3 + 80];
    const size_t bl = wcslen(base);
    int n = 0, i, k;
    FILE *in;
    dir[0] = 0;
    snprintf(f, sizeof f, "%s\\runs.txt", g_out);
    if (!(in = fopen(f, "rb"))) return 0;
    while (fgets(s, sizeof s, in)) {
        char *a = strchr(s, '\t'), *b = a ? strchr(a + 1, '\t') : NULL;
        wchar_t w[MAX_PATH];
        int mine;
        if (!b) continue;
        *a = *b = 0; b[1 + strcspn(b + 1, "\r\n")] = 0;
        if (!MultiByteToWideChar(CP_UTF8, 0, b + 1, -1, w, MAX_PATH) || _wcsnicmp(w, base, bl) || w[bl] != L'\\' || wcschr(w + bl + 1, L'\\')) continue;
        mine = !strcmp(s, run);
        if (a[1] == 'D') { if (mine) wcscpy(dir, w); else if (!_wcsicmp(dir, w)) dir[0] = 0; continue; }
        for (i = k = 0; i < n; i++) if (_wcsicmp(loose[i], w)) { if (k != i) wcscpy(loose[k], loose[i]); k++; }     /* a name used again belongs to the newer video */
        n = k;
        if (!mine) continue;
        if (n == LOOSE_MAX) { memmove(loose[0], loose[1], sizeof loose[0] * (LOOSE_MAX - 1)); n--; }
        wcscpy(loose[n++], w);
    }
    fclose(in);
    for (i = k = 0; i < n; i++) if (_wcsicmp(loose[i], src) && exists(loose[i], 0)) { if (k != i) wcscpy(loose[k], loose[i]); k++; }
    if (*dir && !exists(dir, 1)) dir[0] = 0;
    return k;
}
static int new_run_folder(const Job *j, const wchar_t *base, wchar_t *dir)
{
    int n;
    for (n = 1; n < 1000; n++) {
        wchar_t num[16] = L"";
        if (n > 1) _snwprintf(num, 16, L"_%d", n);
        _snwprintf(dir, MAX_PATH, L"%ls\\Noita_Run_%.8hs_(%lld)%ls", base, j->run, (long long)j->seed, num);       /* a run begins MM-DD-YY */
        dir[MAX_PATH - 1] = 0;
        if (CreateDirectoryW(dir, NULL)) return 1;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    return 0;
}
static void deliver(Job *j)
{
    static wchar_t loose[LOOSE_MAX][MAX_PATH];                   /* move_lock */
    wchar_t src[MAX_PATH], base[MAX_PATH], w[MAX_PATH], dst[MAX_PATH], dir[MAX_PATH];
    char a[MAX_PATH], own[MAX_PATH + 8], *cut = strrchr(j->path, '\\');
    int i, n;
    if (!cut || !MultiByteToWideChar(CP_ACP, 0, j->path, -1, src, MAX_PATH)) return;
    *cut = 0;
    AcquireSRWLockShared(&lock); wcscpy(w, dir_w); strcpy(a, dir_a); ReleaseSRWLockShared(&lock);
    snprintf(own, sizeof own, "%.200s\\clips", g_out);
    wcscpy(base, src); *wcsrchr(base, L'\\') = 0;
    if (*w && *a && !strcmp(a, j->path)) wcscpy(base, w);        /* the same folder, by its full name */
    else if (*w && !*a && !strcmp(own, j->path)) {               /* ffmpeg could not write to the chosen folder itself */
        if (writable_w(w) && move_into(src, w, dst)) { wcscpy(src, dst); wcscpy(base, w); nlog("videos: moved to the chosen folder"); }
        else nmsg("cannot write to the chosen folder, the video stays in the mod's own folder");
    }
    n = (int)wcslen(base);
    while (n > 3 && base[n - 1] == L'\\') base[--n] = 0;
    if (!*j->run) return;
    _snwprintf(w, MAX_PATH, L"%ls\\%ls", base, wcsrchr(src, L'\\') + 1); w[MAX_PATH - 1] = 0;
    wcscpy(src, w);
    n = by_run ? recall(j->run, src, base, loose, dir) : 0;
    if (!by_run || (!n && !*dir)) { remember(j->run, 'L', src); return; }
    if (!*dir) {
        if (!new_run_folder(j, base, dir)) { remember(j->run, 'L', src); nlog("videos: the run's folder could not be made"); return; }
        remember(j->run, 'D', dir);
    }
    for (i = 0; i < n; i++) if (!move_into(loose[i], dir, dst)) nlog("videos: an earlier video of this run is in use, it is moved next time");
    if (!move_into(src, dir, dst)) { remember(j->run, 'L', src); nlog("videos: could not move the video to the run's folder"); return; }
    if (WideCharToMultiByte(CP_ACP, 0, dst + wcslen(base) + 1, -1, a, MAX_PATH, NULL, NULL)) {
        nlog("videos: saved as %s", a);
        if (j->show) snprintf(j->show, MAX_PATH, "%s", a);
    }
}
static DWORD WINAPI deliver_main(LPVOID arg)                     /* may copy to another drive, so not on the game's thread */
{
    Job *j = (Job *)arg;
    AcquireSRWLockExclusive(&move_lock); deliver(j); ReleaseSRWLockExclusive(&move_lock);
    free(j->path); free(j);
    return 0;
}
void folder_deliver(const char *path, char *show)
{
    Job *j = (Job *)calloc(1, sizeof *j);
    HANDLE h;
    if (!j) return;
    if (!(j->path = _strdup(path))) { free(j); return; }
    j->show = show; j->seed = g_seed; strcpy(j->run, run_id);
    if ((h = CreateThread(NULL, 0, deliver_main, j, 0, NULL))) CloseHandle(h); else { free(j->path); free(j); }
}
void folder_run(const char *id) { snprintf(run_id, sizeof run_id, "%s", id ? id : ""); }
void folder_by_run(int on) { by_run = on; }
static int writable(const char *d)
{
    char p[MAX_PATH];
    if (GetFileAttributesA(d) == INVALID_FILE_ATTRIBUTES) SHCreateDirectoryExA(NULL, d, NULL);
    if (!GetTempFileNameA(d, "nc", 0, p)) return 0;
    DeleteFileA(p);
    return 1;
}
void folder_get(char *d, size_t n)                               /* a folder that exists and can be written to */
{
    char a[MAX_PATH];
    AcquireSRWLockShared(&lock); strcpy(a, dir_a); ReleaseSRWLockShared(&lock);
    if (*a) {
        if (writable(a)) { snprintf(d, n, "%s", a); return; }
        nmsg("cannot write to %s, the video goes to the mod's own folder", a);
    }
    snprintf(d, n, "%.200s\\clips", g_out);
    CreateDirectoryA(d, NULL);
}

static void pick(void)
{
    IFileOpenDialog *dlg = NULL;
    IShellItem *it = NULL;
    wchar_t *w = NULL, now[MAX_PATH];
    char d[MAX_PATH];
    DWORD opt = 0;
    if (FAILED(CoCreateInstance(&clsid_dlg, NULL, CLSCTX_INPROC_SERVER, &iid_dlg, (void **)&dlg))) { nmsg("the folder dialog could not be opened"); return; }
    IFileOpenDialog_GetOptions(dlg, &opt);
    IFileOpenDialog_SetOptions(dlg, opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR);
    IFileOpenDialog_SetTitle(dlg, L"Noita Capture: where to save videos");
    folder_get(d, sizeof d);
    if (MultiByteToWideChar(CP_ACP, 0, d, -1, now, MAX_PATH) && SUCCEEDED(SHCreateItemFromParsingName(now, NULL, &iid_item, (void **)&it))) { IFileOpenDialog_SetFolder(dlg, it); IShellItem_Release(it); it = NULL; }
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, g_win)) && SUCCEEDED(IFileOpenDialog_GetResult(dlg, &it))) {
        if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &w)) && w) {
            if (wcslen(w) < 145 && writable_w(w) && WideCharToMultiByte(CP_UTF8, 0, w, -1, picked, sizeof picked, NULL, NULL)) InterlockedExchange(&have_pick, 1);
            else MessageBoxW(g_win, L"Videos cannot be saved in this folder. Please choose another one.", L"Noita Capture", MB_OK | MB_ICONWARNING);
            CoTaskMemFree(w);
        }
        IShellItem_Release(it);
    }
    IFileOpenDialog_Release(dlg);
}
static DWORD WINAPI folder_main(LPVOID what)
{
    if (SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        if (what) pick();
        else {
            char d[MAX_PATH];
            wchar_t w[MAX_PATH];
            AcquireSRWLockShared(&lock); wcscpy(w, dir_w); if (*dir_a) w[0] = 0; ReleaseSRWLockShared(&lock);
            folder_get(d, sizeof d);
            if (*w && writable_w(w)) ShellExecuteW(NULL, L"open", w, NULL, NULL, SW_SHOWNORMAL);
            else if ((INT_PTR)ShellExecuteA(NULL, "open", d, NULL, NULL, SW_SHOWNORMAL) <= 32) nmsg("could not open %s", d);
            else nlog("videos: opened %s", d);
        }
        CoUninitialize();
    }
    InterlockedExchange(&open_n, 0);
    return 0;
}
void folder_ask(int choose)                                      /* 0: show it in Explorer, 1: choose another one */
{
    HANDLE h;
    if (InterlockedExchange(&open_n, 1)) return;                 /* one window at a time */
    if ((h = CreateThread(NULL, 0, folder_main, choose ? (LPVOID)1 : NULL, 0, NULL))) CloseHandle(h);
    else open_n = 0;
}
const char *folder_picked(void) { return InterlockedExchange(&have_pick, 0) ? picked : NULL; }
