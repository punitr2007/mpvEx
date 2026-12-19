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
    /* real-time simulation of the pipelined filter: one source frame every 41.7 ms; per frame the filter waits for the
     * previous interval, downloads its frames, uploads the new frame and submits the next interval */
    double period = 1001.0 / 24.0, step_sum = 0, step_max = 0, wait_sum = 0; int late = 0, nrt = iters;
    double next = now_ms();
    for (int k = 0; k < nrt; k++) {
        double t0 = now_ms();
        if (k > 0) {
            if (svp_gpu_wait(g)) return 8;
            double tw = now_ms() - t0; wait_sum += tw; if (tw > 2.0) late++;
            int n = (k & 1) ? 3 : 2;
            for (int i = 0; i < n; i++) if (svp_gpu_download(g, 2 + i, out, strides)) return 9;
        }
        const uint8_t *planes[3] = { ys[k % NF], uv, NULL };
        int cur = k & 1, prev = cur ^ 1;
        if (svp_gpu_upload(g, cur, planes, strides)) return 10;
        if (k > 0) {
            int n = ((k + 1) & 1) ? 3 : 2;
            double tt[3] = { 0.4, 0.8, 0.2 }; int oo[3] = { 2, 3, 4 };
            if (svp_gpu_submit_interval(g, prev, cur, quality, 0, tt, oo, n)) return 11;
        }
        double st = now_ms() - t0; step_sum += st; if (st > step_max) step_max = st;
        next += period;
        double sl = next - now_ms();
        if (sl > 0) { struct timespec ts = { 0, (long)(sl * 1e6) }; nanosleep(&ts, NULL); }
    }
    svp_gpu_wait(g);
    printf("pipelined, real time (one source frame per %.1f ms, %d frames):\n", period, nrt);
    printf("  filter step blocks %.2f ms on average (max %.2f), of which waiting for the GPU %.2f ms; %d late collections\n",
           step_sum / nrt, step_max, wait_sum / (nrt - 1), late);
    svp_gpu_destroy(g);
    return 0;
}
