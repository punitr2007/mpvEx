#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/svpflow_gpu.h"
#include "synth.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
enum { W = 1280, H = 720, MARGIN = 48 };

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

static void download(SvpGpu *g, int slot, uint8_t *y, uint8_t *uv)
{
    uint8_t *planes[3] = { y, uv, NULL };
    int strides[3] = { W, 2 * ((W + 1) / 2), 0 };
    CHECK(svp_gpu_download(g, slot, planes, strides) == 0);
}

static double psnr_interior(const uint8_t *a, const uint8_t *b)
{
    double mse = 0; long n = 0;
    for (int y = MARGIN; y < H - MARGIN; y++)
        for (int x = MARGIN; x < W - MARGIN; x++) { double d = (double)a[y * W + x] - b[y * W + x]; mse += d * d; n++; }
    mse /= n;
    return mse == 0 ? 99.0 : 10 * log10(255.0 * 255.0 / mse);
}

/* analyse + clean the pair (slot a -> slot b) */
static void pair(SvpGpu *g, int a, int b)
{
    CHECK(svp_gpu_analyse(g, a, b, 1) == 0);
    CHECK(svp_gpu_clean(g) == 0);
}

static void test_translate(double t)
{
    uint8_t *prev = malloc(W * H), *cur = malloc(W * H), *gt = malloc(W * H), *out = malloc(W * H), *blend = malloc(W * H), *uv = malloc(W * H / 2 + 64);
    frame(prev, W, H, 0, 0, 0); frame(cur, W, H, 8, 4, 0); frame(gt, W, H, 8 * t, 4 * t, 0);
    for (int i = 0; i < W * H; i++) blend[i] = (uint8_t)lround((1 - t) * prev[i] + t * cur[i]);
    SvpGpu *g = svp_gpu_create(0, W, H, SVP_PIX_NV12);
    CHECK(g);
    upload_luma(g, 0, prev); upload_luma(g, 1, cur);
    pair(g, 0, 1);
    CHECK(svp_gpu_synthesize(g, 0, 1, 2, t, 0) == 0);
    download(g, 2, out, uv);
    double ps = psnr_interior(out, gt), pb = psnr_interior(blend, gt), pn = psnr_interior(t < 0.5 ? prev : cur, gt);
    int chroma_ok = 1;
    for (int i = 0; i < 2 * ((W + 1) / 2) * ((H + 1) / 2); i++) chroma_ok &= uv[i] == 128;
    printf("translate t=%.2f: synth %.2f dB, blend %.2f dB, nearest %.2f dB (need +6 dB over both)\n", t, ps, pb, pn);
    CHECK(ps >= pb + 6.0 && ps >= pn + 6.0);
    CHECK(chroma_ok);
    free(prev); free(cur); free(gt); free(out); free(blend); free(uv); svp_gpu_destroy(g);
}

static void test_cut_and_fade(void)
{
    uint8_t *a = malloc(W * H), *b = malloc(W * H);
    SvpGpu *g = svp_gpu_create(0, W, H, SVP_PIX_NV12);
    CHECK(g);
    frame(a, W, H, 0, 0, 0);
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) b[y * W + x] = (uint8_t)lround(tex(x + 9000.0, y + 9000.0));   /* unrelated scene */
    upload_luma(g, 0, a); upload_luma(g, 1, b); pair(g, 0, 1);
    CHECK(svp_gpu_scene_cut(g, 0.55) == 1);
    frame(b, W, H, 8, 4, 0);                                                    /* ordinary motion */
    upload_luma(g, 1, b); pair(g, 0, 1);
    CHECK(svp_gpu_scene_cut(g, 0.55) == 0);
    for (int i = 0; i < W * H; i++) b[i] = (uint8_t)(b[i] * 0.92);              /* motion plus an 8% brightness step (a fade is a few percent per frame) */
    upload_luma(g, 1, b); pair(g, 0, 1);
    CHECK(svp_gpu_scene_cut(g, 0.55) == 0);
    puts("scene cut: detected for an unrelated frame, not for motion or a fade");
    free(a); free(b); svp_gpu_destroy(g);
}

static void test_static_logo(void)
{
    enum { LX = 64, LY = 64, LW = 48, LH = 24 };
    uint8_t *f[4], *out = malloc(W * H), *uv = malloc(W * H / 2 + 64);
    SvpGpu *g = svp_gpu_create(0, W, H, SVP_PIX_NV12);
    CHECK(g);
    for (int k = 0; k < 4; k++) {
        f[k] = malloc(W * H);
        frame(f[k], W, H, 6.0 * k, 0, 0);
        for (int y = LY; y < LY + LH; y++) for (int x = LX; x < LX + LW; x++) f[k][y * W + x] = ((x / 4 + y / 4) & 1) ? 235 : 20;
    }
    svp_gpu_reset_state(g);
    upload_luma(g, 0, f[0]);
    for (int k = 1; k < 4; k++) { upload_luma(g, k & 1, f[k]); pair(g, (k - 1) & 1, k & 1); }
    CHECK(svp_gpu_synthesize(g, 0, 1, 2, 0.5, 1) == 0);           /* last pair: slot 0 holds frame 2, slot 1 holds frame 3 */
    download(g, 2, out, uv);
    int diff = 0;
    for (int y = LY; y < LY + LH; y++) for (int x = LX; x < LX + LW; x++) diff += out[y * W + x] != f[2][y * W + x];
    printf("static logo: %d of %d logo pixels differ from the source (want 0)\n", diff, LW * LH);
    CHECK(diff == 0);
    uint8_t *gt = malloc(W * H); frame(gt, W, H, 6 * 2.5, 0, 0);
    double bg = psnr_interior(out, gt);
    printf("static logo: background PSNR %.2f dB (the logo area is inside this window, want > 25)\n", bg);
    CHECK(bg > 25.0);
    for (int k = 0; k < 4; k++) free(f[k]);
    free(gt); free(out); free(uv); svp_gpu_destroy(g);
}

/* one submission per interval must give exactly the frames of the step-by-step calls, and the same cut decision */
static void test_async_interval_matches_sync(void)
{
    uint8_t *prev = malloc(W * H), *cur = malloc(W * H), *a = malloc(W * H), *b = malloc(W * H);
    uint8_t *uva = malloc(W * H / 2 + 64), *uvb = malloc(W * H / 2 + 64);
    frame(prev, W, H, 0, 0, 0); frame(cur, W, H, 8, 4, 0);
    const double ts[3] = { 0.4, 0.8, 0.2 };
    const int outs[3] = { 2, 3, 4 };
    SvpGpu *gs = svp_gpu_create(0, W, H, SVP_PIX_NV12), *ga = svp_gpu_create(0, W, H, SVP_PIX_NV12);
    CHECK(gs && ga);
    upload_luma(gs, 0, prev); upload_luma(gs, 1, cur); pair(gs, 0, 1);
    upload_luma(ga, 0, prev); upload_luma(ga, 1, cur);
    CHECK(svp_gpu_submit_interval(ga, 0, 1, 1, 0, ts, outs, 3) == 0);
    CHECK(svp_gpu_wait(ga) == 0);
    CHECK(svp_gpu_scene_cut(ga, 0.55) == svp_gpu_scene_cut(gs, 0.55));
    for (int i = 0; i < 3; i++) {
        CHECK(svp_gpu_synthesize(gs, 0, 1, 2, ts[i], 0) == 0);
        download(gs, 2, a, uva);
        download(ga, outs[i], b, uvb);
        CHECK(memcmp(a, b, W * H) == 0);
        CHECK(memcmp(uva, uvb, 2 * ((W + 1) / 2) * ((H + 1) / 2)) == 0);
    }
    CHECK(svp_gpu_submit_interval(ga, 0, 1, 1, 0, ts, outs, SVP_MAX_INTERVAL_FRAMES + 1) < 0);     /* too many frames */
    const int bad[1] = { 1 };
    CHECK(svp_gpu_submit_interval(ga, 0, 1, 1, 0, ts, bad, 1) < 0);                               /* output into a source slot */
    puts("async interval: 3 frames identical to the synchronous path, same cut decision");
    free(prev); free(cur); free(a); free(b); free(uva); free(uvb); svp_gpu_destroy(gs); svp_gpu_destroy(ga);
}

int main(void)
{
    test_async_interval_matches_sync();
    test_translate(0.5);
    test_translate(0.25);
    test_cut_and_fade();
    test_static_logo();
    puts("ALL PASS (synth)");
    return 0;
}
