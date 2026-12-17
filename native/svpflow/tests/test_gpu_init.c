#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/svpflow_gpu.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)

static void roundtrip(int w, int h, SvpPixFmt fmt)
{
    SvpGpu *g = svp_gpu_create(0, w, h, fmt);
    CHECK(g != NULL);
    int np = svp_gpu_plane_count(fmt);
    uint8_t *in[3] = {0}, *out[3] = {0};
    int stride[3] = {0};
    for (int p = 0; p < np; p++) {
        stride[p] = svp_gpu_plane_width_bytes(g, p) + 7;          /* deliberately not tight */
        int rows = svp_gpu_plane_height(g, p);
        in[p]  = malloc((size_t)stride[p] * rows);
        out[p] = calloc((size_t)stride[p] * rows, 1);
        for (long i = 0; i < (long)stride[p] * rows; i++) in[p][i] = (uint8_t)((i * 31 + p * 7) ^ (i >> 9));
    }
    CHECK(svp_gpu_upload(g, 0, (const uint8_t *const *)in, stride) == 0);
    CHECK(svp_gpu_passthrough(g, 0, 1) == 0);
    CHECK(svp_gpu_download(g, 1, out, stride) == 0);
    for (int p = 0; p < np; p++) {
        int rows = svp_gpu_plane_height(g, p), wb = svp_gpu_plane_width_bytes(g, p);
        for (int r = 0; r < rows; r++)
            CHECK(memcmp(in[p] + (size_t)r * stride[p], out[p] + (size_t)r * stride[p], wb) == 0);
        free(in[p]); free(out[p]);
    }
    CHECK(!svp_gpu_lost(g));
    svp_gpu_destroy(g);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "--expect-null")) {      /* run with VK_ICD_FILENAMES=/nonexistent */
        CHECK(svp_gpu_create(0, 1920, 1080, SVP_PIX_NV12) == NULL);
        puts("PASS: no Vulkan driver gives NULL, no crash");
        return 0;
    }
    CHECK(svp_gpu_create(99, 1920, 1080, SVP_PIX_NV12) == NULL);           /* bogus device index */
    CHECK(svp_gpu_create(0, 0, 1080, SVP_PIX_NV12) == NULL);               /* bad geometry */
    roundtrip(1920, 1080, SVP_PIX_NV12);
    roundtrip(1918, 1078, SVP_PIX_NV12);                                   /* not a multiple of 16 */
    roundtrip(1919, 1079, SVP_PIX_YUV420P);                                /* odd size, odd chroma */
    roundtrip(854, 480, SVP_PIX_P010);
    roundtrip(854, 480, SVP_PIX_YUV420P10);
    for (int i = 0; i < 20; i++) { SvpGpu *g = svp_gpu_create(0, 640, 360, SVP_PIX_NV12); CHECK(g); svp_gpu_destroy(g); }
    puts("ALL PASS (gpu init)");
    return 0;
}
