#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/svpflow_gpu.h"
#include "../src/svpflow_ref.h"
#include "synth.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
enum { W = 1280, H = 720 };

static void upload_luma(SvpGpu *g, int slot, const uint8_t *y)
{
    int cw = (W + 1) / 2, ch = (H + 1) / 2;
    uint8_t *uv = malloc((size_t)2 * cw * ch);
    memset(uv, 128, (size_t)2 * cw * ch);
    const uint8_t *planes[3] = { y, uv, NULL };
    int strides[3] = { W, 2 * cw, 0 };
    CHECK(svp_gpu_upload(g, slot, planes, strides) == 0);
    free(uv);
}

static SvpGpu *analysed(const uint8_t *prev, const uint8_t *cur)
{
    SvpGpu *g = svp_gpu_create(0, W, H, SVP_PIX_NV12);
    CHECK(g);
    upload_luma(g, 0, prev); upload_luma(g, 1, cur);
    CHECK(svp_gpu_analyse(g, 0, 1, 1) == 0);
    return g;
}

static void test_outlier_replaced_by_median(void)
{
    uint8_t *prev = malloc(W * H), *cur = malloc(W * H);
    frame(prev, W, H, 0, 0, 0); frame(cur, W, H, 5, -3, 0);
    for (int j = 0; j < 8; j++)                       /* one 8x8 block of the current frame is replaced by unrelated noise */
        for (int i = 0; i < 8; i++) cur[(size_t)(300 + j) * W + 480 + i] = (uint8_t)(hash01(i, j, 99) * 255);
    SvpGpu *g = analysed(prev, cur);
    int bw = svp_grid_dim(W, 0), bh = svp_grid_dim(H, 0);
    int16_t *vx = malloc(bw * bh * 2), *vy = malloc(bw * bh * 2);
    int target = (300 / 8) * bw + 480 / 8, got_bw, got_bh;
    /* the block that moves INTO the corrupted area is in prev at (480-5, 300+3) */
    int src = ((300 + 3) / 8) * bw + (480 - 5) / 8;
    CHECK(svp_gpu_read_vectors(g, 0, vx, vy, &got_bw, &got_bh) == 0);
    int raw_wrong = vx[src] != 20 || vy[src] != -12;
    CHECK(svp_gpu_clean(g) == 0);
    CHECK(svp_gpu_read_vectors(g, 0, vx, vy, &got_bw, &got_bh) == 0);
    printf("outlier: raw vector at the corrupted block was %s; after clean (%d,%d) qpel, expected (20,-12)\n",
           raw_wrong ? "wrong" : "already right", vx[src], vy[src]);
    CHECK(vx[src] == 20 && vy[src] == -12);
    (void)target;
    free(vx); free(vy); free(prev); free(cur); svp_gpu_destroy(g);
}

static void all_below(const char *name, const uint8_t *prev, const uint8_t *cur, float limit)
{
    SvpGpu *g = analysed(prev, cur);
    CHECK(svp_gpu_clean(g) == 0);
    int bw, bh;
    float *conf = malloc(svp_grid_dim(W, 0) * svp_grid_dim(H, 0) * sizeof(float)), worst = 0;
    for (int dir = 0; dir < 2; dir++) {
        CHECK(svp_gpu_read_confidence(g, dir, conf, &bw, &bh) == 0);
        for (int i = 0; i < bw * bh; i++) {
            CHECK(conf[i] >= 0.0f && conf[i] <= 1.0f);
            if (conf[i] > worst) worst = conf[i];
        }
    }
    printf("%-28s highest confidence %.3f (limit %.2f)\n", name, worst, limit);
    CHECK(worst < limit);
    free(conf); svp_gpu_destroy(g);
}

static void test_flat_frames_have_low_confidence(void)
{
    uint8_t *a = malloc(W * H), *b = malloc(W * H);
    memset(a, 128, W * H); memset(b, 128, W * H);
    all_below("flat grey pair", a, b, 0.2f);
    memset(a, 100, W * H); memset(b, 120, W * H);
    all_below("flat, brightness change", a, b, 0.2f);
    free(a); free(b);
}

static void test_occlusion_confidence(void)
{
    uint8_t *prev = malloc(W * H), *cur = malloc(W * H);
    frame(prev, W, H, 0, 0, 0); memcpy(cur, prev, W * H);
    for (int j = 0; j < 40; j++)                       /* 40x40 square of different texture moving 16 px right */
        for (int i = 0; i < 40; i++) {
            uint8_t v0 = (uint8_t)tex(900.0 + i, 900.0 + j), v1 = v0;
            prev[(size_t)(400 + j) * W + 200 + i] = v0;
            cur[(size_t)(400 + j) * W + 216 + i] = v1;
        }
    SvpGpu *g = analysed(prev, cur);
    CHECK(svp_gpu_clean(g) == 0);
    int bw, bh;
    float *conf = malloc(svp_grid_dim(W, 0) * svp_grid_dim(H, 0) * sizeof(float));
    CHECK(svp_gpu_read_confidence(g, 0, conf, &bw, &bh) == 0);
    double inner = 0, covered = 0; int ni = 0, nc = 0;
    for (int by = 400 / 8 + 1; by < (440 / 8) - 1; by++) {
        for (int bx = 216 / 8; bx < 240 / 8; bx++) { inner += conf[by * bw + bx]; ni++; }      /* inside the square in both frames */
        for (int bx = 248 / 8; bx < 256 / 8; bx++) { covered += conf[by * bw + bx]; nc++; }    /* background that the square covers */
    }
    inner /= ni; covered /= nc;
    printf("occlusion: confidence inside the moving square %.3f (want > 0.7), on the background it covers %.3f (want < 0.4)\n", inner, covered);
    CHECK(inner > 0.7);
    CHECK(covered < 0.4);
    free(conf); free(prev); free(cur); svp_gpu_destroy(g);
}

int main(void)
{
    test_outlier_replaced_by_median();
    test_flat_frames_have_low_confidence();
    test_occlusion_confidence();
    puts("ALL PASS (clean)");
    return 0;
}
