#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/svpflow_gpu.h"
#include "../src/svpflow_ref.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

#include "synth.h"

typedef struct { int w, h; double dx, dy, zoom; } Case;

static void upload_luma(SvpGpu *g, int slot, const uint8_t *y, int w, int h)
{
    int cw = (w + 1) / 2, ch = (h + 1) / 2;
    uint8_t *uv = malloc((size_t)2 * cw * ch);
    memset(uv, 128, (size_t)2 * cw * ch);
    const uint8_t *planes[3] = { y, uv, NULL };
    int strides[3] = { w, 2 * cw, 0 };
    CHECK(svp_gpu_upload(g, slot, planes, strides) == 0);
    free(uv);
}

static void run_case(const char *name, Case c, int quality, double max_epe)
{
    int w = c.w, h = c.h;
    uint8_t *prev = malloc((size_t)w * h), *cur = malloc((size_t)w * h);
    frame(prev, w, h, 0, 0, 0);
    frame(cur, w, h, c.dx, c.dy, c.zoom);

    SvpGpu *g = svp_gpu_create(0, w, h, SVP_PIX_NV12);
    CHECK(g);
    upload_luma(g, 0, prev, w, h); upload_luma(g, 1, cur, w, h);
    CHECK(svp_gpu_analyse(g, 0, 1, quality) == 0);

    int bw = svp_grid_dim(w, 0), bh = svp_grid_dim(h, 0), gbw = 0, gbh = 0, nb = bw * bh;
    int16_t *gx = malloc(nb * 2), *gy = malloc(nb * 2), *rx = malloc(nb * 2), *ry = malloc(nb * 2);
    CHECK(svp_gpu_read_vectors(g, 0, gx, gy, &gbw, &gbh) == 0);
    CHECK(gbw == bw && gbh == bh);
    svp_ref_match(prev, cur, w, h, quality, rx, ry);

    int agree = 0, inrange = 1, ninterior = 0;
    double epe = 0, cx = (w - 1) / 2.0, cy = (h - 1) / 2.0;
    int maxv = (SVP_SEARCH_R << (svp_pyr_levels(w, h, quality) - 1)) * 4 + 8;
    int margin = (int)(fabs(c.dx) + fabs(c.dy) + (c.zoom ? 40 : 0)) + 16;
    for (int by = 0; by < bh; by++)
        for (int bx = 0; bx < bw; bx++) {
            int i = by * bw + bx;
            agree += gx[i] == rx[i] && gy[i] == ry[i];
            if (abs(gx[i]) > maxv || abs(gy[i]) > maxv) inrange = 0;
            int x0 = bx * 8, y0 = by * 8;
            if (x0 < margin || y0 < margin || x0 + 8 > w - margin || y0 + 8 > h - margin) continue;
            double px = x0 + 3.5, py = y0 + 3.5;
            double ex = c.zoom ? (c.zoom - 1) * (px - cx) : c.dx, ey = c.zoom ? (c.zoom - 1) * (py - cy) : c.dy;
            epe += hypot(gx[i] / 4.0 - ex, gy[i] / 4.0 - ey);
            ninterior++;
        }
    CHECK(ninterior > 20);
    epe /= ninterior;
    double agreement = (double)agree / nb;
    printf("%-34s q%d  EPE %.3f px (limit %.2f)  GPU==ref %.1f%%  [%d interior blocks]\n", name, quality, epe, max_epe, 100 * agreement, ninterior);
    CHECK(epe < max_epe);
    CHECK(agreement >= 0.95);
    CHECK(inrange);                          /* border blocks produce finite, in-range vectors */
    free(prev); free(cur); free(gx); free(gy); free(rx); free(ry);
    svp_gpu_destroy(g);
}

int main(void)
{
    run_case("1080p shift (+5,-3)",     (Case){ 1920, 1080,  5, -3, 0 }, 1, 0.5);
    run_case("1080p shift (+23,0)",     (Case){ 1920, 1080, 23,  0, 0 }, 1, 0.5);
    run_case("1080p zoom 1.02",         (Case){ 1920, 1080,  0,  0, 1.02 }, 1, 0.5);
    run_case("1918x1078 shift (+4,+2)", (Case){ 1918, 1078,  4,  2, 0 }, 1, 0.5);
    run_case("854x480 shift (-6,+3)",   (Case){  854,  480, -6,  3, 0 }, 1, 0.5);
    run_case("854x480 shift (+5,-3)",   (Case){  854,  480,  5, -3, 0 }, 0, 0.5);
    run_case("854x480 shift (+5,-3)",   (Case){  854,  480,  5, -3, 0 }, 2, 0.5);
    puts("ALL PASS (match)");
    return 0;
}
