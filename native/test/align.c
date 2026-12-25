/* align.c - finds the two markers of the in-game test in raw 1920x1080 bgr24 frames (stdin). One line per frame:
 * frame, then for magenta and cyan: sprite x0 y0 x1 y1 (0 = not completely visible), hitbox outline x0 y0 x1 y1 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <fcntl.h>
#include <io.h>
#define W 1920
#define H 1080
static uint8_t p[W * H * 3];
static int is(int m, const uint8_t *q) { return m == 0 ? q[0] > 180 && q[2] > 180 && q[1] < 90 : q[0] > 180 && q[1] > 180 && q[2] < 90; }
static int red(int x, int y) { const uint8_t *q; if (x < 0 || y < 0 || x >= W || y >= H) return 0; q = p + (y * W + x) * 3; return q[2] > 150 && q[1] < 100 && q[0] < 110; }
static int cmp(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }
static int edge(int x, int y, int dx, int dy)                    /* outer edge of the outline, from the sprite's edge outwards; median of 9 lines */
{
    int v[9], n = 0, i, k;
    for (i = -4; i <= 4; i++) {
        int px = x + (dy ? i * 5 : 0), py = y + (dx ? i * 5 : 0), hit = -1;
        for (k = 1; k < 60; k++) if (red(px + dx * k, py + dy * k)) { hit = k; while (red(px + dx * (hit + 1), py + dy * (hit + 1)) && hit < k + 6) hit++; break; }
        if (hit > 0) v[n++] = dx ? x + dx * hit : y + dy * hit;
    }
    if (n < 5) return -1;
    qsort(v, n, sizeof(int), cmp);
    return v[n / 2] + (dx + dy > 0);
}
int main(int argc, char **argv)
{
    int f = 0, m, x, y, size = argc > 1 ? atoi(argv[1]) : 72;       /* the marker's size in pixels */
    _setmode(0, _O_BINARY);
    while (fread(p, 1, sizeof p, stdin) == sizeof p) {
        printf("%d", f++);
        for (m = 0; m < 2; m++) {
            static int cx[W], cy[H]; int b[4] = { 0, 0, 0, 0 }, e[4] = { -1, -1, -1, -1 };
            memset(cx, 0, sizeof cx); memset(cy, 0, sizeof cy);
            for (y = 0; y < H; y++) for (x = 0; x < W; x++) if (is(m, p + (y * W + x) * 3)) { cx[x]++; cy[y]++; }
            for (x = 0; x < W && cx[x] < 30; x++) {} b[0] = x; for (x = W - 1; x >= 0 && cx[x] < 30; x--) {} b[2] = x + 1;
            for (y = 0; y < H && cy[y] < 30; y++) {} b[1] = y; for (y = H - 1; y >= 0 && cy[y] < 30; y--) {} b[3] = y + 1;
            if (b[0] < 3 || b[1] < 3 || b[2] > W - 3 || b[3] > H - 3 || b[2] - b[0] < size - 4 || b[2] - b[0] > size + 4 || b[3] - b[1] < size - 4 || b[3] - b[1] > size + 4) memset(b, 0, sizeof b);
            else { int mx = (b[0] + b[2]) / 2, my = (b[1] + b[3]) / 2; e[0] = edge(b[0], my, -1, 0); e[1] = edge(mx, b[1], 0, -1); e[2] = edge(b[2] - 1, my, 1, 0); e[3] = edge(mx, b[3] - 1, 0, 1); }
            printf(" %d %d %d %d %d %d %d %d", b[0], b[1], b[2], b[3], e[0], e[1], e[2], e[3]);
        }
        printf("\n");
    }
    return 0;
}
