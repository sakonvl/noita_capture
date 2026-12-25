/* name.c - the file name of an exported clip, made from the pattern in the mod settings: $SEED$, $VERSION$, $COORDS$, $LENGTH$ and
 * dates such as $MM-DD-YY$ or $HH-MM-SS$ (YYYY YY MM DD HH SS; MM after HH is minutes). An unknown flag stays as it is. */
#include "nc.h"
#define DEFAULT_NAME "Noita_Replay_$MM-DD-YY$_($SEED$)"

static char pattern[128] = DEFAULT_NAME;
static float px, py;
static int px_known;

void name_set(const char *p) { snprintf(pattern, sizeof pattern, "%s", p && *p ? p : DEFAULT_NAME); }
void name_new_frame(void)                                        /* remembers where the player was, also after death */
{
    int i;
    for (i = 0; i < g_live.h.n_ent; i++) if (g_live.ent[i].kind == K_PLAYER) { px = g_live.ent[i].x; py = g_live.ent[i].y; px_known = 1; return; }
}

static int date_flag(const char *f, const SYSTEMTIME *t, char *o, size_t n)
{
    size_t k = 0;
    int hour = 0, any = 0;
    while (*f && k + 5 < n) {
        if (!_strnicmp(f, "YYYY", 4))    { k += (size_t)sprintf(o + k, "%04d", t->wYear); f += 4; any = 1; }
        else if (!_strnicmp(f, "YY", 2)) { k += (size_t)sprintf(o + k, "%02d", t->wYear % 100); f += 2; any = 1; }
        else if (!_strnicmp(f, "MM", 2)) { k += (size_t)sprintf(o + k, "%02d", hour ? t->wMinute : t->wMonth); f += 2; any = 1; }
        else if (!_strnicmp(f, "DD", 2)) { k += (size_t)sprintf(o + k, "%02d", t->wDay); f += 2; any = 1; hour = 0; }
        else if (!_strnicmp(f, "HH", 2)) { k += (size_t)sprintf(o + k, "%02d", t->wHour); f += 2; any = hour = 1; }
        else if (!_strnicmp(f, "SS", 2)) { k += (size_t)sprintf(o + k, "%02d", t->wSecond); f += 2; any = 1; }
        else if (strchr("-_. ", *f)) o[k++] = *f++;
        else return 0;
    }
    o[k] = 0;
    return any && !*f;
}
static void version(char *o, size_t n)                           /* Noita has no version number, only a build date; it is in the window's title */
{
    char t[160] = "", m[8];
    const char *b;
    int d, y;
    if (g_win) GetWindowTextA(g_win, t, sizeof t);
    b = strstr(t, "Build ");
    if (b && sscanf(b + 6, "%3s %d %d", m, &d, &y) == 3) snprintf(o, n, "%s-%02d-%d", m, d, y);
    else snprintf(o, n, "unknown");
}
static int flag(const char *f, int seconds, const SYSTEMTIME *t, char *o, size_t n)
{
    if (!_stricmp(f, "SEED")) snprintf(o, n, "%lld", (long long)g_seed);
    else if (!_stricmp(f, "VERSION")) version(o, n);
    else if (!_stricmp(f, "COORDS")) { if (px_known) snprintf(o, n, "%.0f,%.0f", floor(px + 0.5), floor(py + 0.5)); else snprintf(o, n, "unknown"); }
    else if (!_stricmp(f, "LENGTH")) snprintf(o, n, "%ds", seconds);
    else return date_flag(f, t, o, n);
    return 1;
}
void name_make(char *o, size_t n, int seconds)                   /* without .mp4; always a valid file name */
{
    static const char *const dev[] = { "CON", "PRN", "AUX", "NUL", "COM", "LPT" };
    SYSTEMTIME t;
    const char *s = pattern;
    char f[128], v[80];
    size_t k = 0, i, len;
    GetLocalTime(&t);
    while (*s && k + 1 < n) {
        const char *e = *s == '$' ? strchr(s + 1, '$') : NULL;
        if (e) {
            len = (size_t)(e - s - 1);
            memcpy(f, s + 1, len); f[len] = 0;
            if (flag(f, seconds, &t, v, sizeof v)) { for (i = 0; v[i] && k + 1 < n; i++) o[k++] = v[i]; s = e + 1; continue; }
        }
        o[k++] = (unsigned char)*s < 32 || (unsigned char)*s > 126 || strchr("<>:\"/\\|?*", *s) ? '_' : *s;
        s++;
    }
    while (k && (o[k - 1] == ' ' || o[k - 1] == '.')) k--;
    o[k] = 0;
    if (!k) snprintf(o, n, "Noita_Replay");
    for (i = 0; i < 6; i++) if (!_strnicmp(o, dev[i], 3)) {      /* names Windows keeps for devices */
        const char *r = o + 3;
        if (i > 3 && *r >= '0' && *r <= '9') r++; else if (i > 3) continue;
        if ((!*r || *r == '.' || *r == ' ')) o[0] = '_';
    }
}
