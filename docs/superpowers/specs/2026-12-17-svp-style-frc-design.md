# SVP-style frame rate conversion for mpvEx: design

Status: approved with amendments (licence and ABI answers applied; research review applied, see section 13). Date: 2026-12-17.
Audience: an engineer who will plan and build this without asking the author again.

## 1. Intent and why

mpvEx should play 24/30 fps video, mostly anime and TV, as smooth 60 fps, with the visual quality and calm pacing of SVP's Android player (`com.svpteam.svp`).

The engine that exists today (`app/src/main/cpp/frc`, described in `INTERPOLATION.md`) is not good enough to ship. It interpolates after mpv has already rendered, so subtitles and OSD get warped, it depends on a screen-capture path that adds latency, and its motion search is a single coarse pass.

SVP's smoothness comes from three things, observed by reverse engineering (`Ideas/svp/ARCHITECTURE.md`, `Ideas/svp/CLONE_SPEC.md`):

1. It works before rendering, as a filter on decoded frames inside mpv. Subtitles and OSD are drawn afterwards at display rate, and mpv's own clock paces the output.
2. Motion estimation is hierarchical: a multi-level image pyramid, block matching with SAD/SATD cost, refinement per level.
3. Synthesis handles occlusions, scene cuts and static overlays (logos, burnt-in text) instead of blindly warping everything.

This design reproduces those behaviours with original code. It does not use, copy or ship any SVP binary, script or asset.

## 2. Goals

- G1. A new mpv video filter, `svpflow`, that converts decoded frames to a fixed output rate (60 fps by default) with motion-compensated in-between frames.
- G2. Runs in real time on the reference device (Snapdragon 8s Gen 3, Adreno 735) for 1080p 23.976 fps H.264 input at 60 fps output: playback speed 1.00x, no dropped-frame growth after start-up.
- G3. Subtitles and OSD rendered by mpv are never interpolated. (Burned-in text and logos are part of the picture; see the anti-goals for the limits.)
- G4. Scene cuts produce no morphing. Static overlays do not smear.
- G5. The target rate is a rational number, chosen per source by the rule in section 7.9 (23.976 gives 60000/1001, an exact 5:2 cadence; 24 gives 60). Matching the display refresh rate is optional. Non-integer ratios must be paced correctly.
- G6. Objectively measurable quality: a decimate-and-reconstruct test (section 8) with PSNR and SSIM numbers.
- G7. A user-facing on/off and quality setting in mpvEx, with a safe automatic fallback to normal playback if the device cannot keep up.

## 3. Non-goals

- Display refresh-rate switching (SVP's AFR) beyond what mpvEx already does.
- 3D side-by-side or over-under handling, backlight/ambilight effects, DLNA, cloud activation. All are SVP features that are out of scope.
- 4K, HDR10/Dolby Vision tone-mapped interpolation in the first version. 10-bit input is accepted (analysis in 8-bit), but quality targets are set on 1080p SDR.
- Neural interpolation (RIFE). It exists in the tree and stays untouched.
- Matching SVP's output pixel for pixel.

## 4. Anti-goals (a failure even if it technically runs)

- Interpolated video that stutters, runs below 1.00x, or accumulates audio drift.
- Visible warping of subtitles, logos or hard cuts.
- Shipping a build whose licence mpvEx cannot comply with (see section 9).
- Heavy runtime baggage: no Python, no VapourSynth, no SVP binaries.
- Claiming zero artifacts on burned-in (hard) subtitles. They are pixels in the video, so the static mask helps only for text that does not move. Moving hard subtitles over moving backgrounds can still smear, and that is a documented limit, not a bug to hide.

## 5. Constraints and facts from the spike

Verified on the reference phone on 2026-12-17:

- mpv accepts `vf=lavfi=[<filter>]` that changes the frame rate. A stub `svpflow` filter gave `vf-fps=60.0` at 1.00x playback on the Ben10 test file (1920x1080 H.264, 23.976 fps). The pre-render position is therefore viable.
- The filter stage needs frames in system memory, so `hwdec=mediacodec-copy` is required while the filter is active.
- CPU motion estimation is not viable: ffmpeg's `minterpolate` (motion-compensated mode) ran at 0.05x. Both motion search and synthesis must run on the GPU.
- The AAR that mpvEx ships (`libs/mpv-android-lib-v0.0.1.aar`) has no custom filters and its FFmpeg has the filter set disabled. A custom build is needed.
- The community libmpv build scripts are OpenGL-only. Vulkan was enabled by building shaderc (from the NDK), libplacebo with Vulkan, and mpv with `-Dvulkan=enabled`. mpvEx needs this because it uses `gpu-context=androidvk`.
- The AAR's `libplayer.so` (JNI glue) is bound to FFmpeg 8 symbol versions (`LIBAVCODEC_62`). The custom build therefore uses FFmpeg 8.1.4. FFmpeg 9.1 fails to load. Moving to a newer FFmpeg requires rebuilding `libplayer.so` from mpv-android sources.
- All native libraries must be 16 KB page aligned. The build scripts already pass `-Wl,-z,max-page-size=16384`.
- Build work lives in `Projects/libmpv-build/`. The stub filter is `deps/ffmpeg/libavfilter/vf_svpflow.c` with a patch under `buildscripts/patches/ffmpeg/`.

## 6. Approaches considered

A. Embed VapourSynth, Python and write SVP-style plugins. Closest to SVP's real structure, but needs a rebuilt mpv with `vf_vapoursynth`, a Python runtime (about 80 MB), and CPU-side motion search. Rejected by the user: too heavy and unsupported on Android.

B. A native FFmpeg filter inside libmpv, with Vulkan compute for motion search and synthesis. Same pre-render position as SVP without the runtime weight. Needs a custom libmpv build. Chosen. The spike confirmed the hook.

C. Keep the current post-render in-swapchain engine and improve its algorithm. Cheapest, but it cannot fix subtitle/OSD interpolation or capture latency. Kept only as the fallback if B's GPU stage cannot reach real time.

User choice: B, with C as fallback, A dropped.

## 7. Design of B

### 7.1 Placement

```
demux -> MediaCodec (copy-back, YUV420 in RAM) -> vf=lavfi=[svpflow=...] -> gpu-next (Vulkan) -> subs/OSD -> display
```

mpv sees `svpflow` as an ordinary lavfi filter. mpvEx sets it at start-up, and can remove or add it at runtime through mpv's `vf` command (as it already does for other filters).

### 7.2 Filter contract (`vf_svpflow.c`)

Options (all with defaults): `fps` (output rate, default 60), `quality` (low/medium/high, selects pyramid depth, search range and block size), `scene_threshold`, `mask_static` (0/1), `gpu` (device index, default 0).

Timing (already working in the stub): each output tick k is at k / fps seconds. For each pair of consecutive source frames (prev, cur) all ticks in [prev_pos, cur_pos) are emitted, with t = (tick - prev_pos) / (cur_pos - prev_pos). One source frame of latency. Flush at end of stream and on seek must emit the last frame (the stub drops the last partial interval; fix this). A seek or discontinuity resets state.

Pixel formats: `mediacodec-copy` delivers `nv12` (verified on the reference phone) and `p010` for 10-bit. The filter accepts `nv12`, `p010`, `yuv420p` and `yuv420p10` directly, so no CPU conversion is added; others are converted by lavfi before the filter.

### 7.3 GPU pipeline (the real work)

The filter owns a private Vulkan instance and device (separate from mpv's renderer) and one compute queue. It uploads each source frame once (YUV planes into storage images or buffers) and downloads each synthesized frame.

Stages per source-frame pair:

1. Pyramid ("Super"): build 3 to 4 levels of the luma image by 2x downsampling (box or Gaussian), 8-bit. 10-bit input is reduced to 8-bit for analysis only; synthesis keeps the source bit depth.
2. Block matching ("Analyse"): per level, coarse to fine. Where the driver exposes `VK_QCOM_image_processing` with `textureBlockMatch` (present on the reference phone's Adreno 735) the SAD cost is computed with the hardware block-match instruction (`textureBlockMatchSADQCOM`); a plain compute-shader implementation is always built, is used elsewhere (desktop testing, other GPUs), and does the sub-pixel refinement. Block size 16x16 at the coarse level and 8x8 at the finest. Candidates are the parent vector, spatial neighbours and zero. Search is a small diamond or exhaustive window around the candidates. Cost is SAD plus a lambda times vector-difference penalty. Finest level adds sub-pixel refinement (half pixel). Run both directions (prev to cur, cur to prev) so occlusions can be detected by forward/backward inconsistency.
3. Vector cleanup: median filter over the vector field, then confidence from cost and from forward/backward agreement.
4. Synthesis ("SmoothFps") at time t: for every output pixel, fetch from prev along `-t * v` and from cur along `(1 - t) * v` using the bidirectional vectors, bilinear filtered. Blend weights come from t, confidence and the occlusion test (if one source is occluded, take the other). Where confidence is low, fall back to a plain temporal blend of prev and cur, then to the nearest frame, so errors degrade gracefully instead of tearing.
5. Scene cut: if the mean block cost at the finest level exceeds a threshold, or histogram distance spikes, the interval is a cut: emit the nearest source frame and skip interpolation. Never blend across a cut.
6. Static mask (`mask_static`): blocks with near-zero motion and low residual over several frames are treated as static overlays. Pixels in them are copied from the nearest source frame instead of warped. This is the observed behaviour behind SVP's "mask still" option.
7. Download the output image to the AVFrame (system memory).

Cost model for 1080p, 59.94 fps from 23.976 (exact 5:2): about 24 pair analyses per second and 48 synthesis passes per second (every fifth output frame is an untouched source frame). At exactly 60 fps the grid drifts against the source and nearly all 60 frames per second would need synthesis. Analysis runs at pyramid resolution, so it is much cheaper than synthesis; the older engine used about 10 ms per frame for a similar job, so the budget (16 ms per output frame, shared with mpv's own rendering) is tight but plausible. Upload (3 MB) and download (3 MB at 60 fps = about 190 MB/s) over unified memory are expected to be acceptable. This is the main risk and the first thing to measure.

Pipelining: the filter keeps two frames of lookahead state and runs the GPU work for tick k+1 while mpv consumes tick k, using a small fence-based ring (2 to 3 output frames), so that GPU latency does not stall `activate()`.

### 7.4 Quality presets

Low: 2 pyramid levels, 16x16 blocks, small search, no sub-pixel. Medium: 3 levels, 16 then 8, sub-pixel at finest. High: 4 levels, wider search, extra refinement. Exact numbers are for the builder to tune against section 8.

### 7.5 App integration

- A setting "Smooth motion (60 fps)" with a quality choice sits beside the existing motion options and is off by default.
- Explicit mpv options while the filter is active: `interpolation=no` (mpv's own temporal interpolation must not process frames a second time), `video-sync=audio` (the default; 60 fps on a 120 Hz panel then paces as an exact 2x repeat; other refresh rates may show cadence judder, which is acceptable because matching the panel is a non-goal), and `hwdec=mediacodec-copy`.
- When on: set `hwdec` to `mediacodec-copy` and `vf` to `lavfi=[svpflow=fps=60:quality=...]` before the file loads. Remove the throwaway `SPIKE-THROWAWAY` block in `MPVView.kt`.
- Source frame rate at or above the target: do not add the filter.
- Stats: show `estimated-vf-fps`, filter GPU time per frame, and dropped frames in the existing stats overlay.
- Fallback: speed is a poor trigger (mpv hides lateness by dropping frames, so speed can read 1.00x while the picture stutters). Trigger on frame counters instead: over a sliding 5 second window, if `vo-delayed-frame-count` plus `frame-drop-count` exceed 5% of output frames, or the filter's own late-output counter (a frame not ready at its deadline) exceeds the same share, remove the filter, show a short notice, and continue with normal playback. Never leave the user with stuttering video.
- Vulkan unavailable or the device cannot create a compute queue: the setting is disabled with an explanation.

### 7.6 Build and distribution

- Keep the custom native libraries (libmpv, FFmpeg libraries) as a repacked AAR produced by `Projects/libmpv-build`. Move that build into a documented, scripted location (the build scripts plus the filter patch), so it is reproducible. Pin NDK 28.2 and FFmpeg 8.1.4.
- Licence route (owner decision): LGPL. FFmpeg is configured without `--enable-gpl`; mpv is built with `-Dgpl=false`. Call made by the author: `--enable-version3` stays on, because FFmpeg lists mbedtls (needed for HTTPS and other TLS network playback) as a version3 library. The FFmpeg libraries are therefore LGPL-3.0 (still LGPL, not GPL). libplacebo is LGPL-2.1+, shaderc is Apache-2.0, the filter source is original. All FFmpeg and mpv libraries stay shared (`.so`) so users can replace them. The x264-based decimate/reconstruct harness is a dev-only tool and is never shipped.
- LGPL compliance for the APK: ship the `.so` files, publish the corresponding source and the build scripts with the filter patch, and add a NOTICE/README section that explains how to rebuild and swap the libraries. If the LGPL build turns out to be broken, GPL-3.0 is a last resort and a product decision: the combined app would be GPL-3.0, so LICENSE and the distribution terms would have to change.
- ABIs (owner decision): release ships arm64-v8a only, as an App Bundle with ABI splits. Debug also builds x86_64 so emulator work still functions, so the custom AAR is built for arm64-v8a and x86_64. armeabi-v7a is dropped; if a fallback is wanted there, keep the old AAR for v7a and disable the setting on 32-bit rather than shipping a broken filter.

### 7.7 Timing contract

- Output timestamps: tick k has pts = anchor + k / fps in the output time base, and its source-time position equals that pts. The picture shown at pts T therefore depicts source time T; the filter does not shift content in time.
- Latency: constant. It is one source-frame interval (prev must wait for cur) plus the GPU ring depth (at most 2 output frames). It only delays when frames arrive, not their pts, and mpv synchronises audio and video on pts, so no explicit compensation is applied. The only compensation needed is at start and after a seek, where the first frames arrive late; mpv's normal buffering absorbs that.
- Anchor and first frame after a seek: mpv resets the filter on seek. State is cleared. The first source frame after the reset is emitted immediately with its own pts (so a seek shows a picture at once) and the tick grid is anchored to that pts, so phase never depends on an absolute clock. Interpolation resumes when the second frame arrives.
- Frame-step: stepping forward advances one output frame (an interpolated frame), which is the least surprising behaviour for a 60 fps stream. Stepping backwards and precise seeks use mpv's own seek, which resets the filter. The builder may add a bypass so a paused frame is always an exact source frame.
- Variable frame rate: t is computed from actual source timestamps, never from the nominal rate. A gap larger than 4x the recent median interval, a duplicate pts, or a backwards pts is a discontinuity: no interpolation across it (hold the previous frame until the next source pts, or reset on a backwards jump).
- End of stream: flush the last interval, so the last source frame is shown for its full duration.

### 7.8 Transfer path

Baseline (step 2 measures it): copy-back. Each source frame is copied from system memory into a host-visible staging buffer, uploaded, and each output frame is copied back the same way. At 1080p yuv420p this is about 3 MB per transfer, about 190 MB/s of readback at 60 fps. On unified-memory phones this should be acceptable, but it is the main risk (R1).

Intended optimisation: `AHardwareBuffer`. Single-channel and 16-bit buffer formats depend on the Android version and the driver, so the formats are queried at runtime (`vkGetAndroidHardwareBufferPropertiesANDROID`) and the staging path remains the fallback on devices that cannot import them. The reference phone runs Android 17 and exposes `VK_ANDROID_external_memory_android_hardware_buffer`. Allocate the filter's input and output images as `AHardwareBuffer`s with CPU read/write and GPU sampled/storage usage, import them as `VkImage` (`VK_ANDROID_external_memory_android_hardware_buffer`), and have the CPU side lock the buffer and read or write the same memory the GPU uses. That removes the staging copies. Output AVFrames can then wrap buffers from a pool. A further step (not planned now) is to let `hwdec=mediacodec` decode directly into AHBs and skip the copy-back entirely, but mpv's lavfi path needs system-memory frames, so it needs more investigation.

Step 2 of the work order measures both: the staging-copy cost and the AHB import-and-lock cost, per output frame at 1080p. Go/no-go: total transfer time at most 3 ms per output frame on the reference device with the GPU otherwise idle.

## 8. Validation

1. Plumbing: `vf-fps` equals the chosen target (59.94 for a 23.976 source), speed 1.00x, dropped frames flat after start-up, on 1080p and 720p, 23.976 and 30 fps sources, for 20 minutes without drift (the Ben10 episode is 23 minutes).
2. Objective quality (decimate and reconstruct): take clips with real or known motion at 120 fps. For 30 to 60, keep every 4th frame as input and every 2nd as ground truth; for 24 to 60, keep every 5th frame as input and every 2nd as ground truth (ground truth at 60 fps is only exactly spaced from a 120 fps master; dropping frames from a 60 fps clip gives uneven 2/3 gaps). Interpolate with `svpflow`, compare with PSNR and SSIM against baselines: nearest frame, plain blend, and ffmpeg `minterpolate`. The engine must beat blend and nearest clearly.
3. Artifact set: scene cuts, a burnt-in subtitle over a moving background, a static logo, fast pans, flat anime backgrounds with line art, fades. Each reviewed by eye on the phone and by a frame-diff script.
4. Performance: GPU time per synthesized frame (target at most 8 ms at 1080p medium), power and temperature over a 10-minute run compared with normal playback.
5. Regression: playback without the filter is unchanged, and the Vulkan renderer still works on the rebuilt libmpv.
6. A/V sync: a clip with synchronised flashes and beeps; with the filter on, the measured offset stays within 20 ms over 10 minutes and after 50 random seeks.
7. Seek: 100 random seeks; the first picture after each seek is a correct, non-stale frame within 300 ms, and no state leaks across seeks.
8. Frame-step: forward steps advance by exactly one output frame; steps over a scene cut never show blended frames.
9. VFR: a clip with variable timestamps (including a gap and a duplicate pts); the output stays monotonic, no interpolation crosses the gap, and sync holds.
10. Metrics, beyond PSNR: SSIM, a temporal-consistency score (flicker between consecutive output frames, measured by warping with the ground-truth motion), and vector end-point error on synthetic clips with known motion (pure translation, rotation, zoom, occlusion) against the ground-truth vectors.

## 9. Risks and open decisions

- R1 (technical): copy-back plus GPU upload/download may exceed the budget on weaker devices. Mitigation: quality presets, automatic fallback, and C as the fallback approach.
- R2 (technical): two Vulkan devices (mpv renderer and filter) compete for the same GPU. Mitigation: measure; use a lower queue priority for the filter.
- R3 (licence, decided): the LGPL route. The spike build was GPL-3.0 (`--enable-gpl --enable-version3`), which mpvEx's Apache-2.0 LICENSE cannot ship with. The shipped build must be rebuilt without `--enable-gpl` and with mpv `-Dgpl=false`, and verified by checking the configure summary and `libmpv` licence output. Consequence if LGPL proves broken and GPL-3.0 is forced: the combined APK is GPL-3.0, LICENSE and distribution terms must change (Apache-2.0 code can be relicensed into GPL-3.0, not the reverse), and that is a product decision, not a build flag.
- R4 (maintenance): the custom AAR pins FFmpeg to match `libplayer.so`. Upgrading either needs a coordinated rebuild.
- R6 (display, hardware): the panel offers 60, 90, 120 and 144 Hz. At 144 Hz a 60 fps stream cannot be paced evenly (2.4 refreshes per frame). Section 7.9 lists the options; whether the vendor ROM honours a requested mode must be tested on the device.
- R5 (scope): the repacked AAR currently covers arm64 only; x86_64 for debug must be added, and armeabi-v7a is dropped (section 7.6).

## 10. Left to the builder

- Exact kernels, workgroup sizes, block and search parameters, thresholds, and the preset table, tuned with the section 8 tests.
- Memory layout of the pyramid and vector images; use of subgroup operations where Adreno and Mali support them.
- How the filter negotiates a Vulkan device (and what to do when the device is lost), threading inside `activate()`, and seek handling.
- Where to put the reproducible build and how CI produces the AAR.
- UI wording and placement of the setting.

## 11. Suggested order of work

0. Rebuild the native libraries on the LGPL route (section 7.6), including x86_64, and verify the licence output.
1. Fix the stub's flush, seek, VFR and anchor handling (section 7.7), add the filter options and a GPU-free test harness (decimate and reconstruct script with the nearest-frame baseline).
2. Vulkan device, upload and download path with a pass-through compute shader; measure both the staging-copy cost and the AHardwareBuffer import cost at 1080p. Go or no-go on R1 here (section 7.8).
3. Pyramid and block matching on the GPU; visualize vectors; unit-compare with a CPU reference on small images.
4. Synthesis with occlusion handling, then scene cut and static mask.
5. App integration, fallback logic, stats overlay.
6. Tuning against section 8, licence decision, packaging.

## 12. Definition of done

| Goal | Done when | Proven by |
|---|---|---|
| G1 filter exists | `lavfi=[svpflow=fps=60]` produces motion-compensated frames | validation 1 and 2 |
| G2 real time | 1080p 23.976 to 60 plays at 1.00x with flat dropped-frame counters, at most 8 ms GPU per frame (medium) | validation 1 and 4 |
| G3 subtitles/OSD | mpv-rendered subtitles and OSD are identical with the filter on and off (frame diff of the subtitle region), within the documented hard-subtitle limits | validation 3 |
| G4 cuts and overlays | no blended frames across scene cuts; static logos stay unwarped | validation 3 and 8 |
| G5 any target rate | 23.976 to 60 and 30 to 60 pace correctly, VFR holds | validation 1, 9 |
| G6 measurable quality | beats nearest and blend on PSNR, SSIM and temporal consistency, with a stated vector end-point error | validation 2 and 10 |
| G7 setting and fallback | setting works, falls back on counter trigger, disabled without Vulkan | validation 5 and a forced-slow test |
| Licence | shipped libraries built LGPL, configure output checked, NOTICE and source/build scripts published | R3 check |

### 7.9 Target rate selection

The app chooses the output rate from the source rate (a rational, never rounded):

- Source up to 26 fps (23.976, 24, 25): multiplier 2.5, giving 59.94, 60 and 62.5. This is an exact 5:2 cadence, with 2 of every 5 source-to-output relationships hitting an exact source frame only once per cycle, so 48 of 60 frames per second are synthesized (23.976 case).
- Source above 26 and up to 31 fps (29.97, 30): multiplier 2, giving 59.94 and 60.
- Source above 31 fps: the filter is not added.
- Optional "match display" mode: when the panel has a mode at least 3x the source rate (144 Hz for 23.976), use multiplier 3 (71.93 fps), so each refresh shows exactly one output frame at 144 Hz with an even cadence and every original frame is still shown untouched. Otherwise use the rules above; 120 Hz divides 59.94 almost exactly (2.002).
- The display mode is requested with mpvEx's existing mechanism (`preferredDisplayModeId`). The device test must check that the ROM actually switches.

## 13. Research review (2026-12-17)

Claims from an outside research note were checked. Facts: `mediacodec-copy` gives nv12 (measured); the reference phone has Android 17, Adreno 735, Vulkan 1.3 and `VK_QCOM_image_processing` with `textureBlockMatch` (read from `cmd gpu vkjson`); 59.94 gives an exact 5:2 cadence (arithmetic). The ANVIL paper (arXiv 2603.26835) exists and reports 12.8 ms for its network pass and 28.4 ms median per-frame latency on an 8 Gen 3, with H.264-only motion vectors that MediaCodec does not expose; these are the authors' own unreproduced numbers. Beebom's Geekbench comparison puts the 8 Gen 3 GPU about 60% above the 8s Gen 3. Claims about RIFE at 187 ms and about 11% frame drops when hot were not found in any source and are not relied on. Decision: stay with classical GPU block matching and synthesis; a small learned refinement stage is deferred until the classical engine is measured (the paper's own gain over motion-compensated blending was under 1 dB at 1080p).
