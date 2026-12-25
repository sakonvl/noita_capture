/* gcc -O1 -Wall -o name_test.exe name_test.c && name_test.exe : the file name flags of ../src/name.c */
#include "../src/name.c"
NcLive g_live; int64_t g_seed = 1472476607; HWND g_win;
static int bad;
static void is(const char *pat, size_t n, const char *want)
{
    char o[128];
    name_set(pat); name_make(o, n, 6);
    if (strcmp(o, want)) { printf("BAD  \"%s\" -> \"%s\", expected \"%s\"\n", pat, o, want); bad++; }
}
int main(void)
{
    SYSTEMTIME t;
    char w[128], o[128];
    HWND h = CreateWindowA("STATIC", "Noita - Build Jan 25 2025 - 15:55:41", 0, 0, 0, 9, 9, NULL, NULL, NULL, NULL);
    is("$COORDS$", 101, "unknown"); is("$VERSION$", 101, "unknown");
    g_win = h;
    g_live.h.n_ent = 2; g_live.ent[0].kind = K_ENEMY; g_live.ent[1].kind = K_PLAYER; g_live.ent[1].x = 227.4f; g_live.ent[1].y = -85.6f; name_new_frame();
    g_live.h.n_ent = 0; name_new_frame();
    GetLocalTime(&t);
    snprintf(w, sizeof w, "Noita_Replay_%02d-%02d-%02d_(1472476607)", t.wMonth, t.wDay, t.wYear % 100); is("", 101, w);
    snprintf(w, sizeof w, "%04d-%02d-%02d", t.wYear, t.wMonth, t.wDay); is("$YYYY-MM-DD$", 101, w);
    snprintf(w, sizeof w, "%02d.%02d", t.wHour, t.wMinute); is("$hh.mm$", 101, w);
    is("$VERSION$ $COORDS$ $LENGTH$ $SEED$", 101, "Jan-25-2025 227,-86 6s 1472476607");
    is("cost $5 $FOO$ $SEED$", 101, "cost $5 $FOO$ 1472476607");
    is("$$SEED$", 101, "$1472476607"); is("$", 101, "$"); is("$$", 101, "$$"); is("$-$", 101, "$-$");
    is("a/b\\c:d*?\"<>|", 101, "a_b_c_d______"); is("..\\..\\x", 101, ".._.._x"); is("name. . ", 101, "name"); is(" . ", 101, "Noita_Replay");
    is("con", 101, "_on"); is("COM1", 101, "_OM1"); is("comet", 101, "comet"); is("console", 101, "console"); is("%d%s", 101, "%d%s");
    is("$SEED$$SEED$$SEED$", 20, "1472476607147247660");
    name_set("Noita_$HH-MM-SS$"); name_make(o, 101, 6); printf("example: %s\n%s\n", o, bad ? "FAILED" : "all names right");
    return bad;
}
