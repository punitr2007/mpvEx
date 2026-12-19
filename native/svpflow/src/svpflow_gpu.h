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

#define SVP_GPU_SLOTS 6              /* 2 source frames + up to 4 synthesized frames of one interval */
#define SVP_MAX_INTERVAL_FRAMES 4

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

/* Motion analysis between two uploaded frames (luma only). quality: 0 low, 1 medium, 2 high.
 * Computes forward (prev blocks into cur) and backward (cur blocks into prev) fields. */
int svp_gpu_analyse(SvpGpu *g, int prev_slot, int cur_slot, int quality);

/* dir 0 = forward, 1 = backward. Finest (8x8) grid, row-major, quarter-pixel units.
 * vx/vy must hold svp_grid_dim(w,0) * svp_grid_dim(h,0) entries. */
int svp_gpu_read_vectors(SvpGpu *g, int dir, int16_t *vx, int16_t *vy, int *blocks_w, int *blocks_h);

/* After svp_gpu_analyse(): replaces both fields (finest grid) by their 3x3 vector median and computes a per-block
 * confidence in [0,1] for each direction from texture, matching error and forward/backward agreement. */
int svp_gpu_clean(SvpGpu *g);

/* dir 0 = forward, 1 = backward; finest grid like svp_gpu_read_vectors. */
int svp_gpu_read_confidence(SvpGpu *g, int dir, float *conf, int *blocks_w, int *blocks_h);

/* Synthesizes the frame at time t in (0,1) between prev and cur into out_slot, using the cleaned fields of the last
 * svp_gpu_analyse()+svp_gpu_clean() on (prev_slot, cur_slot). mask_static copies blocks that have been still for three
 * consecutive pairs from the nearest source frame. */
int svp_gpu_synthesize(SvpGpu *g, int prev_slot, int cur_slot, int out_slot, double t, int mask_static);

/* After svp_gpu_clean(): true when most textured blocks of the last pair match no better than unrelated content
 * (a scene cut). `threshold` is the fraction of such blocks (0.55 is a good default); 0 when the frame is too flat to tell. */
int svp_gpu_scene_cut(const SvpGpu *g, double threshold);

/* Forget temporal state (static-block counters); call on a discontinuity. */
void svp_gpu_reset_state(SvpGpu *g);

/* Asynchronous interval: records analysis, cleanup and the synthesis of n frames (times t[i] in (0,1) into out_slots[i],
 * n <= SVP_MAX_INTERVAL_FRAMES) as one GPU submission and returns without waiting. Call svp_gpu_wait() before reading
 * the output slots, svp_gpu_scene_cut() or uploading into any slot. */
int svp_gpu_submit_interval(SvpGpu *g, int prev_slot, int cur_slot, int quality, int mask_static,
                            const double *t, const int *out_slots, int n);

/* Waits for the last asynchronous submission (no-op if none). 0 on success, negative if the GPU failed. */
int svp_gpu_wait(SvpGpu *g);

/* GPU time of each stage of the last svp_gpu_analyse(), in milliseconds. Returns the number of stages written
 * (0 when the device has no usable timestamps). `names` points to static strings. */
int svp_gpu_timings(const SvpGpu *g, const char **names, float *ms, int max);

/* True when the driver offers VK_QCOM_image_processing block matching and it is in use. */
int svp_gpu_has_qcom_block_match(const SvpGpu *g);

/* Why the last svp_gpu_create() failed (empty after success). Not thread-safe; for logging. */
const char *svp_gpu_last_error(void);

/* Frame geometry, for callers that allocate planes. */
int svp_gpu_plane_count(SvpPixFmt fmt);
int svp_gpu_plane_width_bytes(const SvpGpu *g, int plane);
int svp_gpu_plane_height(const SvpGpu *g, int plane);

#endif
