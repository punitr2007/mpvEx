#define _POSIX_C_SOURCE 200809L
/* Times svp_gpu_analyse per new frame: one pyramid build + forward and backward matching. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/svpflow_gpu.h"
#include "synth.h"

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static int cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }

int main(int argc, char **argv)
{
    int iters = argc > 1 ? atoi(argv[1]) : 100, quality = argc > 2 ? atoi(argv[2]) : 1, w = 1920, h = 1080;
    SvpGpu *g = svp_gpu_create(0, w, h, SVP_PIX_NV12);
    if (!g) { printf("svp_gpu_create failed: %s\n", svp_gpu_last_error()); return 2; }
    int cw = (w + 1) / 2, ch = (h + 1) / 2;
    uint8_t *uv = malloc((size_t)2 * cw * ch);
    memset(uv, 128, (size_t)2 * cw * ch);
    int strides[3] = { w, 2 * cw, 0 };
    double *t = malloc(iters * sizeof(double));
    enum { NF = 6 };
    uint8_t *ys[NF];
    for (int i = 0; i < NF; i++) { ys[i] = malloc((size_t)w * h); frame(ys[i], w, h, 3.0 * i, 1.0 * i, 0); }   /* (3,1) px per frame */
    for (int k = -20; k < iters; k++) {                  /* frames are pre-generated: analyses run back to back, GPU stays busy */
        const uint8_t *planes[3] = { ys[(k + 20) % NF], uv, NULL };
        if (svp_gpu_upload(g, (k + 20) & 1, planes, strides)) return 3;
        if (k < -19) continue;
        double t0 = now_ms();
        if (svp_gpu_analyse(g, (k + 19) & 1, (k + 20) & 1, quality)) return 4;
        if (k >= 0) t[k] = now_ms() - t0;
    }
    double sum = 0; for (int i = 0; i < iters; i++) sum += t[i];
    qsort(t, iters, sizeof(double), cmp);
    printf("analyse 1080p quality %d: mean %.2f ms  p95 %.2f ms  max %.2f ms  (%d iterations)\n", quality, sum / iters, t[(int)(iters * 0.95)], t[iters - 1], iters);
    const char *names[48]; float ms[48];
    int n = svp_gpu_timings(g, names, ms, 48);
    printf("last call, GPU time per stage:\n");
    for (int i = 0; i < n; i++) printf("  %-14s %7.3f ms\n", names[i], ms[i]);
    svp_gpu_destroy(g);
    return 0;
}
