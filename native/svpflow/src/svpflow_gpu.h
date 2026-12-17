/*
 * svpflow GPU engine: private Vulkan compute device, frame slots, transfers.
 * Vulkan is loaded at run time (dlopen), so a missing driver makes
 * svp_gpu_create() return NULL instead of failing to load the library.
 * Original work, LGPL-2.1-or-later.
 */
#ifndef SVPFLOW_GPU_H
#define SVPFLOW_GPU_H

#include <stdint.h>

typedef enum {
    SVP_PIX_NV12,        /* 8-bit, Y plane + interleaved UV (what mediacodec-copy delivers) */
    SVP_PIX_P010,        /* 16-bit container, Y plane + interleaved UV */
    SVP_PIX_YUV420P,     /* 8-bit, three planes */
    SVP_PIX_YUV420P10    /* 16-bit container, three planes */
} SvpPixFmt;

#define SVP_GPU_SLOTS 4

typedef struct SvpGpu SvpGpu;

/* Returns NULL if Vulkan, the requested device, or a compute queue is unavailable. Never aborts. */
SvpGpu *svp_gpu_create(int device_index, int width, int height, SvpPixFmt fmt);
void    svp_gpu_destroy(SvpGpu *g);

/* Plane counts: NV12/P010 use planes[0..1], the planar formats use planes[0..2]. Strides in bytes.
 * Return 0 on success, negative on failure (a lost device also sets svp_gpu_lost). */
int svp_gpu_upload(SvpGpu *g, int slot, const uint8_t *const planes[3], const int strides[3]);
int svp_gpu_download(SvpGpu *g, int slot, uint8_t *const planes[3], const int strides[3]);

/* Compute copy of a whole frame from one slot to another (used by the transfer benchmark). */
int svp_gpu_passthrough(SvpGpu *g, int in_slot, int out_slot);

int svp_gpu_lost(const SvpGpu *g);

/* Why the last svp_gpu_create() failed (empty after success). Not thread-safe; for logging. */
const char *svp_gpu_last_error(void);

/* Frame geometry, for callers that allocate planes. */
int svp_gpu_plane_count(SvpPixFmt fmt);
int svp_gpu_plane_width_bytes(const SvpGpu *g, int plane);
int svp_gpu_plane_height(const SvpGpu *g, int plane);

#endif
