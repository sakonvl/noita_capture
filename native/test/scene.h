/* scene.h - where everything is in frame n; shared by the harness (draws and reports it) and the checker (expects it) */
#define N_BOX 4
#define CAM_W 427.0f
#define CAM_H 240.1875f          /* 427 * 9 / 16 */
typedef struct { float cx, cy, px[N_BOX][4], w[N_BOX][4]; } Scene;
static void scene_at(int n, Scene *s)
{
    int i;
    float k = CAM_W / 1920.0f;
    s->cx = 1000.0f + (float)(n * 37 % 500) * 0.77f; s->cy = -300.0f + (float)(n * 13 % 300) * 0.31f;      /* a camera that jumps every frame */
    for (i = 0; i < N_BOX; i++) {
        float x = (float)(40 + i * 470 + (n * (11 + 6 * i)) % 300), y = (float)(150 + (n * (7 + 4 * i)) % 700);  /* 1080p pixels */
        s->px[i][0] = x; s->px[i][1] = y; s->px[i][2] = x + 80; s->px[i][3] = y + 60;
        s->w[i][0] = s->cx + x * k; s->w[i][1] = s->cy + y * k; s->w[i][2] = s->cx + (x + 80) * k; s->w[i][3] = s->cy + (y + 60) * k;
    }
}
