#define _POSIX_C_SOURCE 200809L
/* Times the per-source-frame work of the filter at 23.976 -> 59.94: upload, analyse, clean, and 2.5 x (synthesize + download). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/svpflow_gpu.h"
#include "synth.h"

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int main(int argc, char **argv)
{
    int iters = argc > 1 ? atoi(argv[1]) : 60, quality = argc > 2 ? atoi(argv[2]) : 1, w = 1920, h = 1080;
    SvpGpu *g = svp_gpu_create(0, w, h, SVP_PIX_NV12);
    if (!g) { printf("svp_gpu_create failed: %s\n", svp_gpu_last_error()); return 2; }
    int cw = (w + 1) / 2, ch = (h + 1) / 2;
    enum { NF = 6 };
    uint8_t *ys[NF], *uv = malloc((size_t)2 * cw * ch), *oy = malloc((size_t)w * h), *ouv = malloc((size_t)2 * cw * ch);
    memset(uv, 128, (size_t)2 * cw * ch);
    for (int i = 0; i < NF; i++) { ys[i] = malloc((size_t)w * h); frame(ys[i], w, h, 3.0 * i, 1.0 * i, 0); }
    int strides[3] = { w, 2 * cw, 0 };
    uint8_t *out[3] = { oy, ouv, NULL };
    double tu = 0, ta = 0, tc = 0, ts = 0, td = 0, tsel = 0, twarp = 0; int nsyn = 0;
    static const double ts_cycle[5] = { 0.4, 0.8, 0.2, 0.6, 0.0 };
    for (int k = -10; k < iters; k++) {
        const uint8_t *planes[3] = { ys[(k + 10) % NF], uv, NULL };
        int cur = (k + 10) & 1, prev = cur ^ 1;
        double t0 = now_ms();
        if (svp_gpu_upload(g, cur, planes, strides)) return 3;
        double t1 = now_ms();
        if (k < -9) continue;
        if (svp_gpu_analyse(g, prev, cur, quality)) return 4;
        double t2 = now_ms();
        if (k == iters - 1) { const char *nm[48]; float ms[48]; int m = svp_gpu_timings(g, nm, ms, 48); printf("  analyse stages:"); for (int j = 0; j < m; j++) printf(" %s %.2f", nm[j], ms[j]); printf("\n"); }
        if (svp_gpu_clean(g)) return 5;
        double t3 = now_ms();
        if (k == iters - 1) { const char *nm[48]; float ms[48]; int m = svp_gpu_timings(g, nm, ms, 48); printf("  clean GPU stages:"); for (int j = 0; j < m; j++) printf(" %s %.2f", nm[j], ms[j]); printf("  (wall %.2f)\n", t3 - t2); }
        int n = (k & 1) ? 3 : 2;                     /* 2.5 interpolated ticks per source frame on average */
        double s_syn = 0, s_dl = 0;
        for (int i = 0; i < n; i++) {
            double a = now_ms();
            if (svp_gpu_synthesize(g, prev, cur, 2, ts_cycle[((k + 100) * 3 + i) % 4], 0)) return 6;
            double b = now_ms();
            if (svp_gpu_download(g, 2, out, strides)) return 7;
            s_syn += b - a; s_dl += now_ms() - b;
            if (k >= 0) {
                const char *names[48]; float ms[48]; int m = svp_gpu_timings(g, names, ms, 48);
                for (int j = 0; j < m; j++) { if (!strcmp(names[j], "select")) tsel += ms[j]; if (!strcmp(names[j], "warp")) twarp += ms[j]; }
                nsyn++;
            }
        }
        if (k >= 0) { tu += t1 - t0; ta += t2 - t1; tc += t3 - t2; ts += s_syn; td += s_dl; }
    }
    printf("1080p NV12, quality %d, %d source frames (mean ms per source frame):\n", quality, iters);
    printf("  upload %.2f  analyse %.2f  clean %.2f  synth %.2f (%.2f per frame)  download %.2f\n", tu / iters, ta / iters, tc / iters, ts / iters, ts / nsyn, td / iters);
    printf("  GPU per synthesized frame: select %.2f  warp %.2f\n", tsel / nsyn, twarp / nsyn);
    printf("  total %.2f ms per source frame; budget at 23.976 fps: 41.7 ms\n", (tu + ta + tc + ts + td) / iters);
    svp_gpu_destroy(g);
    return 0;
}
