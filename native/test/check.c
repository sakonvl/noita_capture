/* check.c - reads raw bgr24 frames (stdin) of an exported clip: check <w> <h> <game frames per video frame> <overlay: 0|1>
 * For every picture: read the frame number from the bits at the top, then compare where the drawn box (blue) and the hitbox
 * outline (red) really are with where they have to be in that frame. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <math.h>
#include <fcntl.h>
#include <io.h>
#include "scene.h"
int main(int c, char **v)
{
    int w = atoi(v[1]), h = atoi(v[2]), stride = atoi(v[3]), ov = atoi(v[4]), f = 0, last = -1, rep = 0, jump = 0, unread = 0, bad = 0, i;
    float k = (float)w / 1920.0f, worst = 0; long nbox = 0;
    size_t n = (size_t)w * h * 3; uint8_t *p = malloc(n);
    _setmode(0, _O_BINARY); (void)c;
    while (fread(p, 1, n, stdin) == n) {
        int id = 0, ok = 1; Scene s;
        for (i = 0; i < 16; i++) { uint8_t *q = p + ((size_t)(40 * k) * w + (size_t)((i * 80 + 40) * k)) * 3; if (q[1] > 170) id |= 1 << i; else if (q[1] > 85) ok = 0; }
        f++;
        if (!ok) { unread++; continue; }
        if (last >= 0) { if (id == last) rep++; else if (id != last + stride) { jump++; if (jump < 6) printf("    frame %d: number %d after %d\n", f, id, last); } }
        last = id;
        scene_at(id, &s);
        for (i = 0; i < N_BOX; i++) {
            float *e = s.px[i], g[4] = { 1e9f, 1e9f, -1, -1 }, d = 0; int x, y, j, m = 24;
            for (y = (int)((e[1] - m) * k); y < (int)((e[3] + m) * k) && y < h; y++) for (x = (int)((e[0] - m) * k); x < (int)((e[2] + m) * k) && x < w; x++) {
                uint8_t *q = p + ((size_t)y * w + x) * 3; int hit;
                if (x < 0 || y < 0) continue;
                hit = ov ? (q[2] > q[1] + 45 && q[2] > q[0] + 20) : (q[0] > 140 && q[1] < 110 && q[2] < 110);
                if (hit) { if (x < g[0]) g[0] = (float)x; if (y < g[1]) g[1] = (float)y; if (x + 1 > g[2]) g[2] = (float)x + 1; if (y + 1 > g[3]) g[3] = (float)y + 1; }
            }
            for (j = 0; j < 4; j++) d = fmaxf(d, fabsf(g[j] - e[j] * k));
            nbox++;
            if (d > 2.01f) { bad++; if (bad < 6) printf("    frame %d (number %d) box %d: found %.0f,%.0f-%.0f,%.0f expected %.1f,%.1f-%.1f,%.1f\n", f, id, i, g[0], g[1], g[2], g[3], e[0]*k, e[1]*k, e[2]*k, e[3]*k); }
            else if (d > worst) worst = d;
        }
    }
    if (f == 1) printf("  number %d,", last); printf("  %d frames: %d repeated, %d jumps, %d unreadable numbers, %ld boxes checked, %d off by more than 2 px (worst good one %.1f px)\n", f, rep, jump, unread, nbox, bad, worst);
    return bad || !f || rep || jump;
}
