/* input.c - noita.exe gets all its input from SDL_PollEvent. The hook only watches; while the editor holds the game, the editor reads
 * the events itself. Synthetic releases are queued so that nothing looks held when the game continues. */
#include "nc.h"
#define QN 64
typedef union { uint32_t type; uint8_t b[56]; int32_t i[14]; } Ev;       /* SDL2: windowID @8; key: state @12 repeat @13 scancode @16 sym @20; mouse: x @20 y @24, button @16 */

PFN_Poll real_poll;
uint8_t  in_down[512];
float    in_x, in_y, in_sx = 1.0f, in_sy = 1.0f;
static uint8_t edge[512];
static int32_t sym[512], win_id = 1, raw_x, raw_y;
static int buttons, clicked, wheel;
int      in_held;
static Ev  q[QN];
static int qh, qn;
static struct { int sc; double at; } later[48];

static void push(const Ev *e) { if (qn < QN) q[(qh + qn++) % QN] = *e; }

static void observe(const Ev *e)
{
    if (e->type == 0x300u || e->type == 0x301u) {
        uint32_t sc = (uint32_t)e->i[4];
        win_id = e->i[2];
        if (sc >= 512u) return;
        if (e->type == 0x300u && !e->b[13]) edge[sc] = 1;
        in_down[sc] = e->type == 0x300u;
        sym[sc] = e->i[5];
    } else if (e->type >= 0x400u && e->type <= 0x402u) {
        raw_x = e->i[5]; raw_y = e->i[6];
        in_x = (float)raw_x * in_sx; in_y = (float)raw_y * in_sy;
        if (e->type == 0x401u) { buttons |= 1 << (e->b[16] & 7); if (e->b[16] == 1) clicked = 1; }
        if (e->type == 0x402u) buttons &= ~(1 << (e->b[16] & 7));
        in_held = buttons >> 1 & 1;
    } else if (e->type == 0x403u) wheel += e->i[5];              /* wheel: x @16 y @20 */
}

static void run_later(void)
{
    int i;
    for (i = 0; i < 48; i++) if (later[i].sc && now_sec() >= later[i].at) {
        int sc = later[i].sc;
        later[i].sc = 0;
        if (sc < 512) edge[sc] = 1;
        else if (sc >= 100000000) wheel += sc - 100000010;       /* 100000010 + n: n clicks of the wheel */
        else { in_x = (float)(sc / 10000); in_y = (float)(sc % 10000); clicked = 1; }     /* a click: x * 10000 + y */
    }
}
void in_press(int sc, double delay)                              /* scripted key press or click (tests) */
{
    int i;
    for (i = 0; i < 48; i++) if (!later[i].sc && sc > 0) { later[i].at = now_sec() + delay; later[i].sc = sc; return; }
}

int __cdecl hook_poll(void *ev)
{
    int r;
    if (qn) {
        if (ev) { *(Ev *)ev = q[qh]; qh = (qh + 1) % QN; qn--; }
        return 1;
    }
    r = real_poll(ev);
    if (r && ev) observe((const Ev *)ev);
    else run_later();
    return r;
}

int in_key(int sc) { int r = edge[sc]; edge[sc] = 0; return r; }
int in_wheel(void) { int r = wheel; wheel = 0; return r; }
int in_click(void) { int r = clicked; clicked = 0; return r; }

void in_editor_begin(void)
{
    Ev e;
    int i;
    for (i = 0; i < 512; i++) if (in_down[i]) {
        memset(&e, 0, sizeof e);
        e.type = 0x301u; e.i[1] = (int32_t)GetTickCount(); e.i[2] = win_id; e.i[4] = i; e.i[5] = sym[i];
        push(&e);
    }
    for (i = 1; i < 8; i++) if (buttons & (1 << i)) {
        memset(&e, 0, sizeof e);
        e.type = 0x402u; e.i[1] = (int32_t)GetTickCount(); e.i[2] = win_id; e.b[16] = (uint8_t)i; e.b[18] = 1; e.i[5] = raw_x; e.i[6] = raw_y;
        push(&e);
    }
    memset(edge, 0, sizeof edge);
    clicked = wheel = in_held = 0;
}

int in_editor_pump(void)
{
    Ev e;
    int run = 1;
    while (real_poll && real_poll(&e)) {
        observe(&e);
        if (e.type == 0x100u) run = 0;                           /* quit: the game has to see it too */
        if (e.type == 0x100u || (e.type >= 0x200u && e.type < 0x300u)) push(&e);
    }
    run_later();
    return run;
}

void in_editor_end(void)
{
    Ev e;
    memset(&e, 0, sizeof e);
    e.type = 0x400u; e.i[1] = (int32_t)GetTickCount(); e.i[2] = win_id; e.i[5] = raw_x; e.i[6] = raw_y;
    push(&e);
    memset(edge, 0, sizeof edge);
    clicked = 0;
}
