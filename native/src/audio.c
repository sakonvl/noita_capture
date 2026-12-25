/* audio.c - finds FMOD and puts a tap at the very end of the game's mix. What happens with the sound is in tracks.c. */
#include "nc.h"

typedef int (__stdcall *PFN_Upd)(void *);
typedef struct {                                                 /* FMOD_DSP_DESCRIPTION (2.0) */
    unsigned sdk; char name[32]; unsigned version; int nin, nout;
    void *create, *release, *reset, *read, *process, *setposition;
    int nparam; void *paramdesc, *setparam[4], *getparam[4], *shouldiprocess, *userdata, *sysreg, *sysdereg, *sysmix, *pad[16];
} DspDesc;

int aud_rate = 48000;
volatile LONG aud_on = 0;
void *g_real_studio_update;
static int want;
static void *tap_studio, *tap_dsp, *master;
static void *the_core;
static struct {
    int (__stdcall *GetCore)(void *, void **); int (__stdcall *GetMaster)(void *, void **);
    int (__stdcall *GetFmt)(void *, int *, int *, int *); int (__stdcall *CreateDSP)(void *, void *, void **);
    int (__stdcall *AddDSP)(void *, int, void *); int (__stdcall *SetPaused)(void *, int);
} fm;

static int __stdcall dsp_read(void *state, float *in, float *out, unsigned n, int ch, int *outch)
{
    (void)state;
    if (outch) *outch = ch;
    if (in && out != in) memcpy(out, in, (size_t)n * (size_t)ch * sizeof(float));
    if (!in) memset(out, 0, (size_t)n * (size_t)ch * sizeof(float));
#ifdef NC_DUMP                                                   /* test/ingame/drops.py: the game's sound */
    {
        static FILE *mf;
        if (!mf) { char p[MAX_PATH]; snprintf(p, sizeof p, "%.240s\\main.f32", g_out); mf = fopen(p, "wb"); nlog("audio: dump starts"); }
        if (mf && ch == 2) fwrite(out, 8, n, mf);
    }
#endif
    if (aud_on && ch >= 1) tracks_block(out, n, ch);
    return 0;
}

void *audio_proc(HMODULE m, const char *name)
{
    char b[128];
    void *p = (void *)GetProcAddress(m, name);
    int n;
    for (n = 4; !p && n <= 32; n += 4) {                         /* stdcall decoration */
        snprintf(b, sizeof b, "_%s@%d", name, n);
        p = (void *)GetProcAddress(m, b);
    }
    return p;
}

void *audio_make_dsp(void *core, void *read)
{
    static const unsigned sdk[] = { 110, 111, 109, 108, 107, 106, 105, 112, 113, 114, 115 };
    void *dsp = NULL;
    DspDesc d;
    int i;
    for (i = 0; i < (int)(sizeof sdk / sizeof sdk[0]) && !dsp; i++) {
        memset(&d, 0, sizeof d);
        d.sdk = sdk[i]; strcpy(d.name, "noita_capture_tap"); d.version = 1; d.nin = d.nout = 1; d.read = read;
        if (fm.CreateDSP(core, &d, &dsp)) dsp = NULL;
    }
    return dsp;
}

static int attach(void *studio, int quiet)
{
    HMODULE hc = GetModuleHandleA("fmod.dll"), hs = GetModuleHandleA("fmodstudio.dll");
    void *core = NULL, *mcg = NULL, *dsp = NULL;
    int rate = 0, a = 0, b = 0, r = -1;
    const char *what = "FMOD is not loaded";
    if (!hc || !hs) goto fail;
    *(void **)&fm.GetCore = audio_proc(hs, "FMOD_Studio_System_GetCoreSystem");
    *(void **)&fm.GetMaster = audio_proc(hc, "FMOD_System_GetMasterChannelGroup");
    *(void **)&fm.GetFmt = audio_proc(hc, "FMOD_System_GetSoftwareFormat");
    *(void **)&fm.CreateDSP = audio_proc(hc, "FMOD_System_CreateDSP");
    *(void **)&fm.AddDSP = audio_proc(hc, "FMOD_ChannelGroup_AddDSP");
    *(void **)&fm.SetPaused = audio_proc(hc, "FMOD_ChannelGroup_SetPaused");
    what = "FMOD functions not found";
    if (!fm.GetCore || !fm.GetMaster || !fm.GetFmt || !fm.CreateDSP || !fm.AddDSP) goto fail;
    what = "no FMOD system yet";
    if ((r = fm.GetCore(studio, &core)) || !core || (r = fm.GetMaster(core, &mcg)) || !mcg) goto fail;
    if (fm.GetFmt(core, &rate, &a, &b) || rate < 8000 || rate > 192000) rate = 48000;
    if (!tracks_alloc()) { what = "out of memory"; goto fail; }
    dsp = audio_make_dsp(core, (void *)dsp_read);
    what = "the audio tap was refused";
    if (!dsp || (r = fm.AddDSP(mcg, 0, dsp))) goto fail;
    tap_studio = studio; tap_dsp = dsp; master = mcg; the_core = core; aud_rate = rate;
    nlog("audio: tap attached, %d Hz", rate);
    return 1;
fail:
    if (!quiet) nlog("audio: %s (%d), trying again", what, r);
    return 0;
}

/* game thread, once per frame. FMOD may not be ready at first and the game may replace its FMOD system: keep trying. */
int __stdcall hook_studio_update(void *self)
{
    static DWORD next;
    static int tries;
    int r = ((PFN_Upd)g_real_studio_update)(self);
    if (tap_dsp && self != tap_studio) { tap_dsp = NULL; master = NULL; tries = 0; next = 0; }
    if (want && !tap_dsp && (LONG)(GetTickCount() - next) >= 0) {
        next = GetTickCount() + (tries < 10 ? 1000u : 15000u);
        attach(self, tries++ > 1);
    }
    if (tap_dsp) tracks_tick(self, the_core);
    return r;
}

void audio_want(int on) { want = on; InterlockedExchange(&aud_on, on); }
int audio_attached(void) { return tap_dsp != NULL; }
void audio_pause_game(int on) { if (master && fm.SetPaused) fm.SetPaused(master, on); }
