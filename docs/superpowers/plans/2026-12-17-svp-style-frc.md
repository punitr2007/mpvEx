# SVP-style Frame Rate Conversion Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship an `svpflow` FFmpeg filter inside an LGPL libmpv build that converts 23.976/30 fps video to 60 fps with GPU motion-compensated interpolation, wired into mpvEx as an opt-in setting.

**Architecture:** A C filter in libavfilter (`vf_svpflow.c`) owns timing (pure-C state machine, host-testable) and a private Vulkan compute engine (`svpflow_gpu.c`: pyramid, hierarchical block matching, bidirectional synthesis). mpv loads it as `vf=lavfi=[svpflow=...]` with `hwdec=mediacodec-copy`, so subtitles and OSD are drawn after it. Native libraries are built by scripts kept in this repo.

**Tech Stack:** C11, Vulkan 1.1 compute, GLSL compiled with `glslc` to embedded SPIR-V, FFmpeg 8.1.4, mpv 0.42, NDK 28.2.13676358, Kotlin (mpvEx), Python 3 with numpy for the dev-only evaluation tool.

**Spec:** `docs/superpowers/specs/2026-12-17-svp-style-frc-design.md` (revised after the research review in its section 13)

**Deviation from spec (author's call):** mpv cannot read a filter's private counters, so the fallback in section 7.5 uses only mpv's own counters (`vo-delayed-frame-count`, `frame-drop-count`). The filter additionally logs `svpflow: late=<n>/<m>` at warning level every 5 s for diagnostics.

## Global Constraints

- Output rate is rational and chosen per source (spec 7.9): 23.976 gives 60000/1001, 24 gives 60, 29.97 gives 60000/1001; option `fps` accepts rationals such as `60000/1001`; filter options: `fps`, `quality` (`low|medium|high`), `scene_threshold`, `mask_static` (0/1), `gpu` (device index, default 0).
- Shipped libraries: FFmpeg without `--enable-gpl` and with `--enable-version3` (needed for mbedtls); mpv `-Dgpl=false`; all FFmpeg and mpv libraries shared; NOTICE plus source and build scripts published.
- Pins: NDK 28.2.13676358, FFmpeg 8.1.4 (ABI `LIBAVCODEC_62` must match the AAR's `libplayer.so`), mpv 0.42.0, libplacebo with Vulkan, shaderc from the NDK.
- Every native library 16 KB aligned (`-Wl,-z,max-page-size=16384`), stripped in the AAR.
- ABIs: release arm64-v8a only; debug also x86_64; armeabi-v7a dropped.
- Input needs `hwdec=mediacodec-copy`; while the filter is active set `interpolation=no`, `video-sync=audio`.
- Budgets on the reference device (Snapdragon 8s Gen 3, Adreno 735): at most 8 ms GPU per synthesized 1080p frame (medium), at most 3 ms transfer per output frame, playback 1.00x.
- Fallback trigger: over a 5 s window, `vo-delayed-frame-count` + `frame-drop-count` above 5% of output frames removes the filter.
- No SVP binary, script or asset is used or copied.

## Review Focus

Spec-implied conditions that no obvious task test covers, most likely first; each is pinned by a test in the owning task.

1. Frame sizes that are not multiples of the block size or have odd chroma (e.g. 1918x1078, 854x480): no crash, no edge garbage. Pinned in Task 6.
2. Seeks and pauses while GPU work is in flight (fence pending, frame queued): no stale frame, no deadlock, no leak. Pinned in Task 3.
3. Source rate at or above the target, unknown (0/0) rate, and single-frame video (cover art): filter passes through unchanged. Pinned in Task 3.
4. Vulkan missing or device lost at runtime: filter degrades to pass-through and the player keeps playing. Pinned in Task 5.
5. Flat anime backgrounds and fades (zero-texture blocks, uniform luminance change): no random vectors, falls back to blend. Pinned in Task 7 and Task 8.

---

### Task 1: Reproducible LGPL native build

**Files:**
- Create: `native/build/env.sh`, `native/build/build-libs.sh`, `native/build/apply-filter.sh`, `native/build/verify-license.sh`, `native/build/repack-aar.sh`, `native/build/README.md`, `native/NOTICE`
- Create: `native/build/patches/{libplacebo,mpv,ffmpeg-configure}.patch` (the Vulkan, `-Dgpl=false` and configure changes made in the spike)
- Modify: `app/build.gradle.kts:226` (AAR file name only)

**Interfaces:**
- Produces: `native/build/build-libs.sh --arch <arm64|x86_64>` leaves libraries in `$WORK/prefix/<abi>/lib`; `native/build/apply-filter.sh <ffmpeg-dir>` copies `native/svpflow/src/*` into `libavfilter/` and patches `Makefile`/`allfilters.c`; `native/build/repack-aar.sh` writes `app/libs/mpv-android-lib-svp.aar` from the stock AAR with libraries swapped.
- Consumes: the spike build tree in `Projects/libmpv-build` as the reference for exact flags.

- [ ] **Step 1: Write `verify-license.sh <libdir>`** failing on any of: `libavutil.so` containing the string `GPL version 2 or later` without `LGPL`; missing string `LGPL version 3 or later`; mpv build option `gpl` not `false` in `meson-info/intro-buildoptions.json`; any library not aligned to `0x4000`; missing `svpflow` in `libavfilter.so`; missing `androidvk` in `libmpv.so`.
- [ ] **Step 2: Run it against the spike libraries** (`Projects/libmpv-build/src/buildscripts/prefix/arm64-v8a/lib`). Expected: FAIL on the licence checks (spike was GPL).
- [ ] **Step 3: Implement `build-libs.sh`** by porting the spike scripts: configure FFmpeg with `--enable-version3` and without `--enable-gpl`, build shaderc then libplacebo (`-Dvulkan=enabled -Dshaderc=enabled`) then mpv (`-Dgpl=false -Dvulkan=enabled`), per arch, using `cores`-limited jobs and the venv for `jsonschema`.
- [ ] **Step 4: Build arm64 and x86_64, run `verify-license.sh`.** Expected: PASS for both. If mpv `-Dgpl=false` fails to configure, record the exact error in `native/build/README.md` and stop: that is the trigger for the GPL product decision in spec section 9.
- [ ] **Step 5: Implement `repack-aar.sh`**, point `app/build.gradle.kts:226` at the new AAR, run `./gradlew :app:installStandardDebug`, play any video on the device. Expected: plays, same as stock.
- [ ] **Step 6: Commit** the `native/` tree and the gradle line.

### Task 2: Timing state machine (pure C)

**Files:**
- Create: `native/svpflow/src/svpflow_timing.h`, `native/svpflow/src/svpflow_timing.c`, `native/svpflow/tests/test_timing.c`, `native/svpflow/tests/Makefile`

**Interfaces:**
- Produces:
  - `typedef enum { SVP_TICK_INTERP, SVP_TICK_COPY_PREV, SVP_TICK_COPY_CUR } SvpTickKind;`
  - `typedef struct { int64_t out_pts; double t; SvpTickKind kind; } SvpTick;` (`out_pts` in units of 1/fps)
  - `void svp_timing_init(SvpTiming *s, int fps_num, int fps_den);`
  - `void svp_timing_reset(SvpTiming *s);`
  - `int svp_timing_push(SvpTiming *s, double src_time, SvpTick *out, int max_out);` returns the number of ticks for the interval ending at this frame; first frame after reset returns one `COPY_CUR` tick at its own time.
  - `int svp_timing_flush(SvpTiming *s, SvpTick *out, int max_out);` emits the final interval's last tick.

- [ ] **Step 1: Write failing tests** in `test_timing.c` (plain asserts): `test_24p_to_60` (push 100 frames at 1001/24000 s with fps 60/1, ticks strictly increase by exactly 1, count equals `floor(99*1001/24000*60)` plus 1, every `t` in [0,1)); `test_cadence_5_2` (fps 60000/1001 from 24000/1001: `t` repeats the exact cycle 0, 0.4, 0.8, 0.2, 0.6 over 1000 ticks, exactly one exact-source tick per 5, no drift); `test_anchor_after_reset` (grid starts at the first post-reset frame's own time, no catch-up ticks); `test_vfr_gap` (a gap above 4x the median interval yields only `COPY_PREV` ticks, never `INTERP`); `test_duplicate_pts` (second push with equal time yields 0 ticks); `test_backwards_pts` (time goes backwards: state resets, one `COPY_CUR` tick); `test_flush_emits_last` (after flush the final source frame has been shown for its interval); `test_source_faster_than_target` (120 fps source, 60 fps target: ticks never repeat a frame time, no `t` outside [0,1)).
- [ ] **Step 2: Run `make -C native/svpflow/tests test_timing && ./test_timing`.** Expected: FAIL (link error).
- [ ] **Step 3: Implement the functions** in `svpflow_timing.c` using integer `out_pts = llround(anchor*fps) + n` and double `t = (tick_time - prev_time) / (cur_time - prev_time)`. Median interval over the last 8 deltas.
- [ ] **Step 4: Run the tests.** Expected: all PASS.
- [ ] **Step 5: Commit.**

### Task 3: Filter wiring on the timing core, host harness

**Files:**
- Create: `native/svpflow/src/vf_svpflow.c` (replaces the spike stub, which stays in `Projects/libmpv-build` only), `native/svpflow/tests/host-ffmpeg.sh`, `native/svpflow/tests/filter_test.sh`
- Modify: `native/build/apply-filter.sh` (copy the new files)

**Interfaces:**
- Consumes: Task 2 API.
- Produces: filter `svpflow` with options listed in Global Constraints; frame synthesis is still nearest-source (`static AVFrame *svp_synthesize(SvpFlow *s, const AVFrame *prev, const AVFrame *cur, double t)`, replaced in Task 8); logs `svpflow: late=<n>/<m>` every 5 s at warning level.

- [ ] **Step 1: Write `host-ffmpeg.sh`**: builds a minimal host FFmpeg (`--disable-everything --enable-filter=svpflow,testsrc2,fps,format,null --enable-protocol=file --enable-muxer=framecrc,null --enable-encoder=rawvideo --enable-decoder=rawvideo --enable-demuxer=lavfi`) with the filter applied, into `$WORK/host-ffmpeg`.
- [ ] **Step 2: Write failing `filter_test.sh`** with cases: `24000/1001 -> 60` for 10 s gives pts strictly increasing by 1 in 1/60 units and the expected frame count; `seek-like reset` (two concatenated segments with a pts jump) restarts the grid; `pass-through` cases from Review Focus 3 (`fps=24` on a 24 fps source, 0/0 rate, single frame) output the frames unchanged (framecrc equal to input); `flush` case: last source frame appears in the output.
- [ ] **Step 3: Run it.** Expected: FAIL (filter not yet on timing core).
- [ ] **Step 4: Implement `vf_svpflow.c`:** `activate()` consumes frames, converts `pts * tb` to seconds, calls `svp_timing_push`, emits clones via `svp_synthesize`, handles EOF with `svp_timing_flush`, resets state on `AVFILTER_FLAG`-level flush (`ff_inlink_acknowledge_status` with seek) and on discontinuity; pass-through when the input rate is `>= fps`, unknown, or the stream has one frame. Set `FilterLink.frame_rate` and output time base `1/fps`.
- [ ] **Step 4a: Add the in-flight test** (Review Focus 2): inject a reset while a fake slow `svp_synthesize` (env var `SVPFLOW_TEST_DELAY_MS`) holds queued output; assert no frame from before the reset is emitted afterwards and valgrind/ASan reports no leak.
- [ ] **Step 5: Run `filter_test.sh`.** Expected: PASS.
- [ ] **Step 6: Commit.**

### Task 4: Evaluation harness (dev-only)

**Files:**
- Create: `tools/frc-eval/requirements.txt` (numpy), `tools/frc-eval/synth_clips.py`, `tools/frc-eval/metrics.py`, `tools/frc-eval/run_eval.py`, `tools/frc-eval/test_metrics.py`

**Interfaces:**
- Produces:
  - (clips are always generated at 120 fps as the master; ground truth is every 2nd frame, inputs are every 4th (30 fps case) or every 5th (24 fps case), per spec section 8 item 2)
  - `synth_clips.make_clip(kind: str, w: int, h: int, fps: int, seconds: float) -> (frames: np.ndarray[T,H,W,3] uint8, flow: np.ndarray[T-1,H,W,2] float32)` for kinds `translate`, `rotate`, `zoom`, `occlude`, `cut`, `fade`, `static_logo`, `anime_flat`.
  - `metrics.psnr(a, b) -> float`, `metrics.ssim(a, b) -> float`, `metrics.temporal_consistency(frames, flow) -> float`, `metrics.epe(flow_est, flow_gt) -> float`.
  - `run_eval.py --clip <kind> --engine <nearest|blend|minterpolate|svpflow> --source-fps <24|30> --ffmpeg <path>` prints a JSON line with all four metrics against the ground-truth 60 fps frames taken from the 120 fps master. Uses host ffmpeg with libx264 for I/O only.

- [ ] **Step 1: Write failing `test_metrics.py`:** identical frames give `psnr == inf` and `ssim == 1.0`; a known 1-pixel shift gives `epe` of 1.0 for a perfect flow of 1; `temporal_consistency` of a pure translation clip with ground-truth flow is below 1e-3.
- [ ] **Step 2: Run `python -m pytest tools/frc-eval`.** Expected: FAIL (modules missing).
- [ ] **Step 3: Implement** the modules (SSIM with an 8x8 uniform window is enough; no skimage).
- [ ] **Step 4: Run the tests.** Expected: PASS.
- [ ] **Step 5: Record baselines**: run `run_eval.py` for `nearest`, `blend`, `minterpolate` on every clip kind and save to `tools/frc-eval/baselines.json`. These are the numbers Task 8 must beat.
- [ ] **Step 6: Commit.**

### Task 5: Vulkan engine skeleton and transfer go/no-go

**Files:**
- Create: `native/svpflow/src/svpflow_gpu.h`, `native/svpflow/src/svpflow_gpu.c`, `native/svpflow/src/svpflow_vk_ahb.c` (Android only), `native/svpflow/tests/bench_transfer.c`, `native/svpflow/tests/test_gpu_init.c`

**Interfaces:**
- Produces:
  - `typedef enum { SVP_PIX_NV12, SVP_PIX_P010, SVP_PIX_YUV420P, SVP_PIX_YUV420P10 } SvpPixFmt;`
  - `SvpGpu *svp_gpu_create(int device_index, int width, int height, SvpPixFmt fmt);` returns NULL if Vulkan or a compute queue is unavailable (never aborts).
  - `void svp_gpu_destroy(SvpGpu *g);`
  - `int svp_gpu_upload(SvpGpu *g, int slot, const uint8_t *const planes[3], const int strides[3]);` (two planes used for NV12 and P010)
  - `int svp_gpu_download(SvpGpu *g, int slot, uint8_t *const planes[3], const int strides[3]);`
  - `int svp_gpu_passthrough(SvpGpu *g, int in_slot, int out_slot);` (a compute copy, used by the benchmark)
  - `int svp_gpu_lost(const SvpGpu *g);`

- [ ] **Step 1: Write failing `test_gpu_init.c`:** create at 1920x1080 and 1918x1078, upload a gradient, passthrough, download, assert bytes identical; `svp_gpu_create` with a bogus `device_index` returns NULL; with `VK_ICD_FILENAMES=/nonexistent` returns NULL without crashing (Review Focus 4); after `svp_gpu_destroy` no Vulkan validation errors (run with `VK_LOADER_LAYERS_ENABLE=*validation*`).
- [ ] **Step 2: Run on the desktop** (RADV and NVIDIA via `VK_ICD_FILENAMES`). Expected: FAIL (not implemented).
- [ ] **Step 3: Implement** instance, device, one compute queue, host-visible coherent staging buffers, a ring of 4 image slots (YUV planes as `R8`/`R16` storage images), `svp_gpu_passthrough` as a GLSL compute shader compiled by `glslc` into `svpflow_spv.h`. Device-lost results set the `lost` flag; callers must then pass frames through.
- [ ] **Step 4: Run the test.** Expected: PASS on both desktop GPUs, for NV12 and YUV420P input.
- [ ] **Step 5: Implement the AHB path** in `svpflow_vk_ahb.c`: allocate input and output slots as `AHardwareBuffer` with CPU read/write plus GPU sampled/storage usage, import with `VK_ANDROID_external_memory_android_hardware_buffer`, expose the locked pointers through the same upload/download functions.
- [ ] **Step 6: Write and run `bench_transfer`** on the phone (NDK-built, `adb push`, run): prints mean and p95 milliseconds for upload plus passthrough plus download at 1080p `NV12` (the real input format, verified on the phone) and `P010`, staging path and AHB path, 600 iterations each. The AHB path first queries the formats the driver can import and falls back to staging when it cannot; add a test that forces the fallback. **Gate:** if the best path exceeds 3 ms total, stop and decide with the owner (options: lower resolution analysis only, approach C). Record the numbers in `native/svpflow/BENCH.md`.
- [ ] **Step 7: Commit.**

### Task 6: Pyramid and hierarchical block matching

**Files:**
- Create: `native/svpflow/src/shaders/pyramid.comp`, `native/svpflow/src/shaders/match.comp`, `native/svpflow/src/svpflow_ref.c` (CPU reference), `native/svpflow/tests/test_match.c`
- Modify: `native/svpflow/src/svpflow_gpu.[ch]`

**Interfaces:**
- Consumes: Task 5 slots and `SvpGpu`.
- Produces:
  - `int svp_gpu_has_qcom_block_match(const SvpGpu *g);` true when `VK_QCOM_image_processing` and its `textureBlockMatch` feature are enabled; env `SVPFLOW_FORCE_PLAIN=1` forces false.
  - `int svp_gpu_analyse(SvpGpu *g, int prev_slot, int cur_slot, int quality);` computes forward and backward vector fields into internal images, 16x16 blocks at the coarsest level and 8x8 at the finest (medium: 3 levels, half-pixel at the finest).
  - `int svp_gpu_read_vectors(SvpGpu *g, int dir, int16_t *vx, int16_t *vy, int *blocks_w, int *blocks_h);` for tests, quarter-pixel units.
  - `void svp_ref_match(const uint8_t *prev, const uint8_t *cur, int w, int h, int quality, int16_t *vx, int16_t *vy);`

- [ ] **Step 1: Write failing `test_match.c`:** synthetic textured frames shifted by (+5, -3) px, (+23, 0) px (beyond one-level range), and a 2x zoom; assert the GPU field's mean end-point error against the known flow is below 0.5 px at the finest level on interior blocks and that GPU and `svp_ref_match` agree on at least 95% of blocks; sizes 1920x1080, 1918x1078, 854x480 (Review Focus 1: no out-of-bounds reads, border blocks valid).
- [ ] **Step 2: Run on the desktop GPU.** Expected: FAIL.
- [ ] **Step 3: Implement** `pyramid.comp` (2x downsample of 8-bit luma; 10-bit reduced to 8-bit for analysis) and `match.comp` (candidates: parent vector, left/top/top-right neighbours, zero; small diamond refinement; cost SAD plus lambda times vector difference to the parent), in `svpflow_gpu.c` the dispatch order coarse to fine and the same for the reverse direction; implement `svp_ref_match` as a plain C mirror of the same algorithm.
- [ ] **Step 4: Run the test.** Expected: PASS on RADV and NVIDIA.
- [ ] **Step 5: Run it on the phone** (NDK-built test binary) with `SVPFLOW_FORCE_PLAIN=1` and record GPU time per `svp_gpu_analyse` at 1080p medium in `BENCH.md`. Expected: well under half the 8 ms budget. If it is above 4 ms, do Step 6; otherwise Step 6 is optional.
- [ ] **Step 6: Add the hardware path** `match_qcom.comp` (GLSL `GL_QCOM_image_processing`, `textureBlockMatchSADQCOM`, unnormalised-coordinate samplers created with the image-processing flag), selected when `svp_gpu_has_qcom_block_match` is true (the reference phone reports `textureBlockMatch = 1.0`). Extend `test_match.c` to run both paths on the phone against `svp_ref_match` with the same 95% agreement and EPE limits, and record both timings in `BENCH.md`. The plain path stays the sub-pixel refiner and the desktop path.
- [ ] **Step 7: Commit.**

### Task 7: Vector cleanup and confidence

**Files:**
- Create: `native/svpflow/src/shaders/clean.comp`, `native/svpflow/tests/test_clean.c`
- Modify: `native/svpflow/src/svpflow_gpu.[ch]`

**Interfaces:**
- Consumes: Task 6 vectors.
- Produces: `int svp_gpu_clean(SvpGpu *g);` applies a 3x3 vector median, computes per-block confidence in [0,1] from SAD relative to block energy and from forward/backward agreement (`|v_fwd + v_bwd|` at the matched block); `int svp_gpu_read_confidence(SvpGpu *g, float *conf, int *blocks_w, int *blocks_h);`

- [ ] **Step 1: Write failing `test_clean.c`:** an isolated wrong vector inside a uniform field is replaced by the median; a zero-texture frame pair (flat grey, and a uniform brightness change) gives confidence below 0.2 on every block (Review Focus 5); an occlusion clip (square moving over a background) gives low confidence on the uncovered region and high on the interior of the moving square.
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement** the shader and wrapper.
- [ ] **Step 4: Run the test.** Expected: PASS.
- [ ] **Step 5: Commit.**

### Task 8: Synthesis, scene cut, static mask; integrate and pass the quality gates

**Files:**
- Create: `native/svpflow/src/shaders/synth.comp`, `native/svpflow/src/shaders/stats.comp` (block-cost histogram for cuts, static-block tracking), `native/svpflow/tests/test_synth.c`
- Modify: `native/svpflow/src/svpflow_gpu.[ch]`, `native/svpflow/src/vf_svpflow.c`

**Interfaces:**
- Consumes: Tasks 5 to 7.
- Produces: `int svp_gpu_synthesize(SvpGpu *g, int prev_slot, int cur_slot, int out_slot, double t, int mask_static);` and `int svp_gpu_scene_cut(SvpGpu *g, double threshold);`. In `vf_svpflow.c` `svp_synthesize` now: cut -> nearest source; low-confidence blocks -> temporal blend, then nearest; otherwise bidirectional warp (`prev` sampled at `-t*v`, `cur` at `(1-t)*v`, bilinear), occluded side dropped by forward/backward test; with `mask_static`, blocks near zero motion with low residual for 3 consecutive pairs copy the nearest source.

- [ ] **Step 1: Write failing `test_synth.c`:** on the `translate` clip the synthesized middle frame has PSNR at least 6 dB above plain blend and above nearest; at a cut the output equals a source frame bit-exactly (no blended pixel); with `mask_static` on `static_logo` the logo region equals the source region exactly while the background moves; for `fade` no cut is flagged.
- [ ] **Step 2: Run.** Expected: FAIL.
- [ ] **Step 3: Implement** the shaders, wrappers and the `vf_svpflow.c` integration (slot rotation, one fence-guarded ring of 2 output frames; on `svp_gpu_lost` switch to pass-through).
- [ ] **Step 4: Run `test_synth`, then the host harness**: `python tools/frc-eval/run_eval.py` for all clip kinds with `--engine svpflow`. **Gate:** on `translate`, `rotate`, `zoom`, `occlude`, `anime_flat` it beats `nearest` and `blend` on PSNR, SSIM and temporal consistency (spec G6); `cut` and `static_logo` show no regression against `nearest`. Save results to `tools/frc-eval/results.json`.
- [ ] **Step 5: Run on the phone** with the Ben10 file through `repack-aar.sh`: GPU time per synthesized frame at most 8 ms, `speed=1.00x`, counters flat after start-up (same method as the spike). Record in `BENCH.md`.
- [ ] **Step 6: Commit.**

### Task 9: mpvEx integration, fallback and stats

**Files:**
- Create: `app/src/main/java/app/marlboroadvance/mpvex/ui/player/SvpTargetRate.kt`, `app/src/test/java/app/marlboroadvance/mpvex/ui/player/SvpTargetRateTest.kt`, `app/src/main/java/app/marlboroadvance/mpvex/ui/player/SvpFlowFallback.kt`, `app/src/test/java/app/marlboroadvance/mpvex/ui/player/SvpFlowFallbackTest.kt`
- Modify: `app/build.gradle.kts` (add `testImplementation("junit:junit:4.13.2")`), `app/src/main/java/app/marlboroadvance/mpvex/preferences/MotionPreferences.kt` (enum entry `SVPFLOW("Smooth Motion (60 fps)", ...)` in `MotionMethod`, plus `svpQuality`, `svpTargetFps`), `app/src/main/java/app/marlboroadvance/mpvex/ui/player/MPVView.kt` (remove the `SPIKE-THROWAWAY` block, apply options), `app/src/main/java/app/marlboroadvance/mpvex/ui/preferences/` (the existing motion preferences screen: quality choice and notice text)

**Interfaces:**
- Produces:
  - `object SvpTargetRate { fun choose(sourceNum: Int, sourceDen: Int, displayModesHz: List<Float>, matchDisplay: Boolean): Pair<Int, Int>? }` returns the output rate as a fraction, or null when the filter must not be added (spec 7.9).
  - `class SvpFlowFallback(windowMs: Long = 5000, maxBadShare: Double = 0.05) { fun onSample(timeMs: Long, outputFrames: Long, delayed: Long, dropped: Long): Boolean }` returns true when the filter must be removed.
  - In `MPVView.initOptions()`: when `MotionMethod.SVPFLOW` is selected and Vulkan is available, set `hwdec=mediacodec-copy`, `interpolation=no`, `video-sync=audio`, `vf=lavfi=[svpflow=fps=<num>/<den>:quality=<svpQuality>]` with the rate from `SvpTargetRate.choose` (skip the filter when it returns null).
  - A 1-second poller reading `container-fps`, `estimated-vf-fps`, `vo-delayed-frame-count`, `frame-drop-count`, `decoder-frame-drop-count`, feeding `SvpFlowFallback` and the existing stats overlay; on trigger run `MPVLib.command("vf", "remove", "@svp")` (the filter is added with label `@svp`) and show a short toast.

- [ ] **Step 0: Write failing `SvpTargetRateTest`:** 24000/1001 gives 60000/1001; 24/1 gives 60/1; 25/1 gives 125/2; 30000/1001 gives 60000/1001; 30/1 gives 60/1; 50/1 and 60/1 give null; with `matchDisplay = true` and modes `[60, 90, 120, 144]`, 24000/1001 gives 72000/1001 (3x); with `matchDisplay = true` and modes `[60, 120]` it gives 60000/1001. Run, see it fail, implement `SvpTargetRate.choose`, see it pass.
- [ ] **Step 1: Write failing `SvpFlowFallbackTest`:** `stays_off_when_healthy` (0% bad over 10 s returns false throughout); `trips_above_5_percent` (6% bad over 5 s returns true once the window is full); `ignores_short_burst` (a burst under 1 s in an otherwise healthy 5 s window returns false); `resets_after_seek` (counters going backwards clear the window).
- [ ] **Step 2: Run `./gradlew :app:testStandardDebugUnitTest --tests '*SvpFlowFallbackTest'`.** Expected: FAIL.
- [ ] **Step 3: Implement `SvpFlowFallback`.**
- [ ] **Step 4: Run the tests.** Expected: PASS.
- [ ] **Step 5: Implement the preferences entry, option application, poller, stats and the settings UI**; Vulkan unavailable disables the setting with an explanation. Remove the spike block.
- [ ] **Step 6: Build and install, play the Ben10 file with the setting on.** Expected: `estimated-vf-fps` about 60, subtitles (add an external `.srt`) are sharp and unwarped, and toggling the setting off restores normal playback.
- [ ] **Step 7: Commit** only the files listed above (the working tree has unrelated uncommitted changes; stage by path).

### Task 10: Device validation, NOTICE and definition of done

**Files:**
- Create: `native/svpflow/tests/device/{sync_clip.sh,seek_stress.sh,vfr_clip.sh,run_device.sh}`, `docs/superpowers/specs/2026-12-17-svp-style-frc-results.md`
- Modify: `native/NOTICE`, `README.md` (LGPL rebuild section)

**Interfaces:**
- Consumes: everything above. Produces: a results file filled in against spec section 12.

- [ ] **Step 1: Write `run_device.sh`** driving the phone with adb and reading logcat stats: 20-minute drift run (Ben10), A/V sync clip (flash and beep, offset at most 20 ms over 10 min and after 50 seeks), 100 random seeks (first picture within 300 ms and correct), frame-step (forward steps advance exactly one output frame, none blended across a cut), VFR clip with a gap and a duplicate pts, forced-slow test (throttle with a very high quality setting) that must trigger fallback.
- [ ] **Step 2: Run it.** Expected: every check prints PASS; any FAIL is a defect to fix in the owning task before continuing.
- [ ] **Step 2a: Check display switching:** with "match display" on and a 23.976 source, confirm via `dumpsys display` that the active mode becomes 144 Hz (3x, 71.93 fps) and with it off that 120 Hz (59.94 fps) is requested; record whether the ROM honours each request (spec risk R6).
- [ ] **Step 3: Measure power and temperature** over a 10-minute 60 fps run versus normal playback (`dumpsys batterystats`, thermal status) and record both.
- [ ] **Step 4: Fill the results file** as a table: each goal G1 to G7 and the licence row, the test that proves it, the measured value, pass or fail.
- [ ] **Step 5: Update `native/NOTICE` and `README.md`** with the LGPL statement, library versions, and how to rebuild and replace the libraries (`native/build/README.md`).
- [ ] **Step 6: Commit.**
