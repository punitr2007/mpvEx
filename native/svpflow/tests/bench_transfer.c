#define _POSIX_C_SOURCE 200809L
/* Transfer benchmark: upload + compute copy + download per frame. Usage: bench_transfer [iters] [nv12|p010] */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/svpflow_gpu.h"

static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static int cmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return (x > y) - (x < y); }
static void report(const char *name, double *v, int n)
{
    double sum = 0;
    for (int i = 0; i < n; i++) sum += v[i];
    qsort(v, n, sizeof(double), cmp);
    printf("  %-10s mean %6.3f ms   p95 %6.3f ms   max %6.3f ms\n", name, sum / n, v[(int)(n * 0.95)], v[n - 1]);
}

int main(int argc, char **argv)
{
    int iters = argc > 1 ? atoi(argv[1]) : 600;
    SvpPixFmt fmt = (argc > 2 && !strcmp(argv[2], "p010")) ? SVP_PIX_P010 : SVP_PIX_NV12;
    int w = 1920, h = 1080;
    SvpGpu *g = svp_gpu_create(0, w, h, fmt);
    if (!g) { printf("svp_gpu_create failed: %s\n", svp_gpu_last_error()); return 2; }
    uint8_t *in[3] = {0}, *out[3] = {0}; int stride[3] = {0};
    for (int p = 0; p < svp_gpu_plane_count(fmt); p++) {
        stride[p] = svp_gpu_plane_width_bytes(g, p);
        size_t sz = (size_t)stride[p] * svp_gpu_plane_height(g, p);
        in[p] = malloc(sz); out[p] = malloc(sz); memset(in[p], 0x55, sz); memset(out[p], 0, sz);
    }
    double *up = malloc(iters * sizeof(double)), *cp = malloc(iters * sizeof(double)), *dn = malloc(iters * sizeof(double)), *tot = malloc(iters * sizeof(double));
    for (int i = -20; i < iters; i++) {                  /* 20 warm-up iterations */
        double t0 = now_ms();
        if (svp_gpu_upload(g, 0, (const uint8_t *const *)in, stride)) return 3;
        double t1 = now_ms();
        if (svp_gpu_passthrough(g, 0, 1)) return 3;
        double t2 = now_ms();
        if (svp_gpu_download(g, 1, out, stride)) return 3;
        double t3 = now_ms();
        if (i >= 0) { up[i] = t1 - t0; cp[i] = t2 - t1; dn[i] = t3 - t2; tot[i] = t3 - t0; }
    }
    const char *x = getenv("SVPFLOW_XFER");
    printf("%s 1080p, memory pref '%s', %d iterations\n", fmt == SVP_PIX_NV12 ? "NV12" : "P010", x ? x : "auto", iters);
    report("upload", up, iters); report("gpu copy", cp, iters); report("download", dn, iters); report("total", tot, iters);
    svp_gpu_destroy(g);
    return 0;
}
