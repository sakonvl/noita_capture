/* marks.c - hitbox accuracy in crowded pictures. Reads raw 1920x1080 bgr24 frames; finds the two marker sprites (16x16 world pixels,
 * hitbox 24x24, same centre) and the place where a 24x24 outline fits best, whatever other red boxes are around.
 * One line per frame: frame, then for magenta and cyan: found(1/0) dx dy score(0..1000), dx,dy = outline minus where it has to be. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <io.h>
#define W 1920
#define H 1080
#define R 60                                                     /* search distance in pixels */
static uint8_t p[W * H * 3], red[H][W];
static int is(int m, const uint8_t *q) { return m == 0 ? q[0] > 180 && q[2] > 180 && q[1] < 90 : q[0] > 180 && q[1] > 180 && q[2] < 90; }
int main(int argc, char **argv)
{
    double s = argc > 1 ? atof(argv[1]) : 1920.0 / 427.0;        /* pixels per world pixel */
    int f = 0, m, x, y, size = (int)(16 * s + 0.5);
    _setmode(0, _O_BINARY);
    while (fread(p, 1, sizeof p, stdin) == sizeof p) {
        for (y = 0; y < H; y++) for (x = 0; x < W; x++) { const uint8_t *q = p + (y * W + x) * 3; red[y][x] = q[2] > 150 && q[1] < 100 && q[0] < 110; }
        printf("%d", f++);
        for (m = 0; m < 2; m++) {
            static int cx[W], cy[H]; int x0, x1, y0, y1, dx, dy, best = -1, n = 0, half = (int)(12 * s + 0.5), i; double sx = 0, sy = 0, mx, my;
            memset(cx, 0, sizeof cx); memset(cy, 0, sizeof cy);
            for (y = 0; y < H; y++) for (x = 0; x < W; x++) if (is(m, p + (y * W + x) * 3)) { cx[x]++; cy[y]++; }
            for (x0 = 0; x0 < W && cx[x0] < 24; x0++) {} for (x1 = W; x1 > 0 && cx[x1 - 1] < 24; x1--) {}
            for (y0 = 0; y0 < H && cy[y0] < 24; y0++) {} for (y1 = H; y1 > 0 && cy[y1 - 1] < 24; y1--) {}
            if (x1 - x0 < size - 4 || x1 - x0 > size + 4 || y1 - y0 < size - 4 || y1 - y0 > size + 4 || x0 < half + R || y0 < half + R || x1 > W - half - R || y1 > H - half - R) { printf(" 0 0 0 0"); continue; }
            mx = (x0 + x1) / 2.0; my = (y0 + y1) / 2.0;
            for (dy = -R; dy <= R; dy++) for (dx = -R; dx <= R; dx++) {
                int l = (int)(mx + dx - 12 * s + 0.5) + 1, r = (int)(mx + dx + 12 * s + 0.5) - 2, t = (int)(my + dy - 12 * s + 0.5) + 1, b = (int)(my + dy + 12 * s + 0.5) - 2, c = 0, k = 0;
                for (i = l; i <= r; i += 2) { c += red[t][i] + red[b][i]; k += 2; }
                for (i = t; i <= b; i += 2) { c += red[i][l] + red[i][r]; k += 2; }
                c = c * 1000 / k;
                if (c > best) { best = c; n = 0; sx = sy = 0; }
                if (c == best) { n++; sx += dx; sy += dy; }
            }
            printf(" 1 %.2f %.2f %d", sx / n, sy / n, best);
        }
        printf("\n");
    }
    return 0;
}
