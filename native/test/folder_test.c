/* folder_test.exe <empty work dir> : one folder per run, see ../src/folder.c
 * gcc -O1 -Wall -o folder_test.exe folder_test.c -lole32 -lshell32 -luser32 */
#include <stdarg.h>
#include "../src/folder.c"
char g_out[MAX_PATH]; int64_t g_seed;
static int bad;
static char show[MAX_PATH];
void nlog(const char *f, ...) { va_list v; va_start(v, f); printf("    "); vprintf(f, v); puts(""); va_end(v); }
void nmsg(const char *f, ...) { va_list v; va_start(v, f); printf("    MSG "); vprintf(f, v); puts(""); va_end(v); }
static void video(const char *run, int seed, const char *name)   /* what an export does, but waiting for the move */
{
    char d[MAX_PATH], p[MAX_PATH * 2];
    Job j;
    FILE *f;
    folder_get(d, sizeof d);
    snprintf(p, sizeof p, "%s\\%s", d, name);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) { printf("BAD  the test would overwrite %s\n", p); bad++; }
    f = fopen(p, "wb"); fprintf(f, "%s %s", run, name); fclose(f);
    memset(&j, 0, sizeof j); j.path = p; j.show = show; j.seed = seed; strcpy(j.run, run); strcpy(show, name);
    deliver(&j);
}
static wchar_t root[MAX_PATH];
static void is(int want, const wchar_t *rel)
{
    wchar_t w[MAX_PATH * 2];
    _snwprintf(w, MAX_PATH * 2, L"%ls\\%ls", root, rel);
    if ((GetFileAttributesW(w) != INVALID_FILE_ATTRIBUTES) != want) { printf("BAD  %ls %s\n", rel, want ? "is missing" : "should not exist"); bad++; }
}
#define A "12-21-26_20-00-00"
#define B "12-21-26_21-00-00"
#define C "12-21-26_22-00-00"
static void all(void)
{
    HANDLE h;
    wchar_t w[MAX_PATH * 2];
    folder_by_run(1);
    puts("one video: no folder");           video(A, 7, "a.mp4"); is(1, L"a.mp4"); is(0, L"Noita_Run_12-21-26_(7)");
    puts("other run, one video");           video(B, 8, "b.mp4"); is(1, L"b.mp4"); is(1, L"a.mp4");
    puts("second video: folder, both in");  video(A, 7, "a_2.mp4"); is(0, L"a.mp4"); is(0, L"a_2.mp4"); is(1, L"Noita_Run_12-21-26_(7)\\a.mp4"); is(1, L"Noita_Run_12-21-26_(7)\\a_2.mp4"); is(1, L"b.mp4");
    puts("third, same name: numbered");     video(A, 7, "a.mp4"); is(1, L"Noita_Run_12-21-26_(7)\\a_3.mp4"); is(0, L"a.mp4");
    if (strcmp(show, "Noita_Run_12-21-26_(7)\\a_3.mp4")) { printf("BAD  shown as %s\n", show); bad++; }
    puts("same seed and day, another run"); video(C, 7, "c.mp4"); is(1, L"c.mp4"); video(C, 7, "c_2.mp4"); is(1, L"Noita_Run_12-21-26_(7)_2\\c.mp4"); is(0, L"Noita_Run_12-21-26_(7)\\c.mp4");
    puts("first video deleted by hand");    _snwprintf(w, MAX_PATH * 2, L"%ls\\b.mp4", root); DeleteFileW(w); video(B, 8, "b2.mp4"); is(1, L"b2.mp4"); is(0, L"Noita_Run_12-21-26_(8)");
    puts("first video open in a player");   _snwprintf(w, MAX_PATH * 2, L"%ls\\b2.mp4", root); h = CreateFileW(w, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    video(B, 8, "b3.mp4"); is(1, L"b2.mp4"); is(1, L"Noita_Run_12-21-26_(8)\\b3.mp4"); CloseHandle(h);
    puts("...and moved with the next one"); video(B, 8, "b4.mp4"); is(0, L"b2.mp4"); is(1, L"Noita_Run_12-21-26_(8)\\b2.mp4"); is(1, L"Noita_Run_12-21-26_(8)\\b4.mp4");
    puts("switched off, then on");          folder_by_run(0); video("12-22-26_01-00-00", 9, "d.mp4"); video("12-22-26_01-00-00", 9, "e.mp4"); is(1, L"d.mp4"); is(1, L"e.mp4"); folder_by_run(1);
    video("12-22-26_01-00-00", 9, "f.mp4"); is(1, L"Noita_Run_12-22-26_(9)\\d.mp4"); is(1, L"Noita_Run_12-22-26_(9)\\e.mp4"); is(1, L"Noita_Run_12-22-26_(9)\\f.mp4");
    puts("a name used again by another run"); video("x1-01-01_1", 1, "same.mp4"); _snwprintf(w, MAX_PATH * 2, L"%ls\\same.mp4", root); DeleteFileW(w);
    video("x2-01-01_1", 2, "same.mp4"); video("x1-01-01_1", 1, "g.mp4"); is(1, L"same.mp4"); is(1, L"g.mp4");
    puts("run not known");                  video("", 0, "n1.mp4"); video("", 0, "n2.mp4"); is(1, L"n1.mp4"); is(1, L"n2.mp4");
}
int main(int c, char **v)
{
    wchar_t w[MAX_PATH], o[MAX_PATH];
    char u[900];
    (void)c;
    snprintf(g_out, sizeof g_out, "%s\\out", v[1]); CreateDirectoryA(g_out, NULL);
    MultiByteToWideChar(CP_ACP, 0, g_out, -1, o, MAX_PATH);
    puts("== a chosen folder ffmpeg cannot write to (moved there)"); _snwprintf(w, MAX_PATH, L"%ls\\\x0436\x0436", o); wcscpy(root, w);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, u, 900, NULL, NULL); folder_set(u); all();
    puts("== a chosen folder that exists (short name)"); _snwprintf(w, MAX_PATH, L"%ls\\Vid\x00e9os \x0436", o); CreateDirectoryW(w, NULL); wcscpy(root, w);
    WideCharToMultiByte(CP_UTF8, 0, w, -1, u, 900, NULL, NULL); folder_set(u); all();
    puts("== the mod's own folder"); _snwprintf(root, MAX_PATH, L"%ls\\clips", o); folder_set(""); all();
    puts(bad ? "FAILED" : "all right");
    return bad;
}
