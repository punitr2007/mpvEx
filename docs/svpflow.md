# svpflow: smooth motion for mpvEx

`svpflow` converts 23.976/24/25/30 fps video to a higher frame rate with **motion-compensated interpolation on the
GPU**, in the style of SVP (SmoothVideo Project), using original code only. It is a video filter inside libmpv, so it
runs on decoded frames *before* mpv renders them: subtitles and the OSD are drawn afterwards at display rate and are
never warped.

## How it fits together

```
MediaCodec (copy-back, NV12/P010) -> vf=lavfi=[svpflow=fps=N/D:quality=Q] -> gpu-next (Vulkan) -> subtitles/OSD -> screen
```

| Piece | Where | What it does |
|---|---|---|
| Timing core | `native/svpflow/src/svpflow_timing.[ch]` | Maps source frame times to a fixed output tick grid (exact 5:2 cadence for 23.976 to 59.94, variable frame rate, discontinuities, flush). Pure C, host-tested. |
| Filter | `native/svpflow/src/vf_svpflow.c` | FFmpeg filter: pass-through when the source is fast enough or Vulkan is unavailable; otherwise drives the engine per source frame. |
| GPU engine | `native/svpflow/src/svpflow_gpu.[ch]`, `shaders/*.comp` | Vulkan compute (loaded at run time): luma pyramid, hierarchical 16/8 px block matching in both directions with half and quarter pixel refinement, 3x3 vector median, confidence from texture, match error and forward/backward agreement, per-4x4 vector selection over the neighbouring blocks, overlapped bilinear bidirectional warp, scene-cut detection, optional static-overlay lock. |
| CPU reference | `native/svpflow/src/svpflow_ref.[ch]` | The same integer matching algorithm on the CPU, so GPU and CPU vectors can be compared block for block. |
| Native build | `native/build/` | Reproducible build of libmpv + FFmpeg with Vulkan and the filter, **LGPL only** (see below). |
| Quality gate | `tools/frc-eval/` | Dev-only decimate-and-reconstruct harness (PSNR, SSIM, temporal consistency) against nearest-frame, blend and ffmpeg `minterpolate` baselines. |
| App logic | `SvpTargetRate.kt`, `SvpFlowFallback.kt` | Chooses the output rate per source and turns the filter off when the device cannot keep up. |

### Output rate

| Source | Output | Why |
|---|---|---|
| up to 26 fps, a display mode is a whole multiple of x2 (144 Hz for 24) | x2: 47.95, 48 | every second frame is an untouched source frame, three refreshes per frame at 144 Hz, half the synthesis work |
| up to 26 fps, no such mode (60/90/120 Hz panels) | x2.5: 59.94, 60, 62.5 | exact 5:2 cadence, one of every five output frames is an untouched source frame |
| 26 to 31 fps | x2: 59.94 / 60 | |
| faster than 31 fps | filter not added | |
| film rate and "match display" on a panel whose mode divides x3 | x3: 71.93 (144 Hz) | one output frame per refresh |

### Slow devices

mpv hides lateness by dropping frames, so playback speed alone says nothing. The app watches mpv's
`vo-delayed-frame-count` and `frame-drop-count`; if more than 5% of output frames are delayed or dropped over 5 s the
filter removes itself and playback continues unconverted.

## Requirements and limits

- Vulkan 1.1 with a compute queue; `hwdec=mediacodec-copy` (frames must be in system memory).
- 1080p is the quality target. 10-bit input is analysed in 8 bit and synthesized at full depth. No 4K/HDR tuning yet.
- Hard-coded (burned-in) subtitles are part of the picture and can smear when they move over a moving background.
  Static overlays are only locked with `mask_static=1` (off by default: no measurable gain on real logos).
- A brightness change of more than a few percent in one frame step is treated as a scene cut (nearest frame is shown).

## Measured

Reference device: Snapdragon 8s Gen 3 (Adreno 735). Details in `native/svpflow/BENCH.md`.

- Frame transfer (upload + download), 1080p NV12: about 0.86 ms per output frame.
- Motion analysis, 1080p, medium quality: 15.6 ms per source frame pair (24 per second). The Qualcomm hardware block
  matcher (`VK_QCOM_image_processing`) is present and is the next optimisation.
- Quality gate (`tools/frc-eval/gate.py`): beats nearest-frame and blend on translation, rotation, occlusion,
  anime-style flat shapes, cuts, static logos and fades; ties blend within tolerance on the near-static zoom clip.
- On-device playback (iQOO Neo 10R, 1080p 24 fps H.264, medium, 2026-12-24): nine opens out of nine held 48.0 fps with
  0 to 22 drops in the first second; a full 2 minute run dropped none after that, A-V +0.00002 s. Seeking: 0 drops after it.
- GPU clock: the Adreno governor sees the filter's short bursts as a light load and at random held a clock about 1.8x too
  low, so the same video either played perfectly or dropped 300 frames in seconds, on a cool phone. `boost_clock()` jumps
  to the top clock once per source frame and hands control straight back (64 to 39 ms per source frame in
  `bench_pipeline`, 11 late frames to 0). Holding the boost instead is not safe: it is device-wide and survives a crash.
- Sustained filter speed with the boost, software decode: medium 48 fps 1.28x real time, high 48 fps 0.88x, medium 60 fps 0.78x.
- Real film, every second frame dropped and rebuilt (134 frames, luma): 30.60 dB at high and 29.93 dB at medium quality,
  against 27.58 dB before the 2026-12-24 selection/overlap change, 26.48 dB for a blend and 32.18 dB for RIFE 4.6.
  `tools/frc-eval/film_eval.py` repeats this check.
- Known cost of the bilinear warp: the synthetic slow-zoom clips miss the gate against a plain blend (SSIM 0.983 and 0.981,
  limits 0.984 and 0.986).
- A phone's own refresh rate setting can cap the panel (seen: 120 Hz instead of 144), and then 48 fps is not evenly divided.
- Offline rendering (see below): desktop RTX 3050 about 1.9x real time; Xiaomi Mi A2 (Adreno 512) 0.0715x real time.

## Build and test

```sh
# tests that need no phone (desktop Vulkan GPU, host ffmpeg is built by the script)
make -C native/svpflow/tests check-gpu-init check-match check-clean check-synth
native/svpflow/tests/host-ffmpeg.sh && native/svpflow/tests/filter_test.sh
( cd tools/frc-eval && python -m pytest -q && python run_eval.py --engines svpflow --sweep results.json && python gate.py )

# native libraries for the app (arm64; x86_64 for emulators)
native/build/build-libs.sh arm64
native/build/verify-license.sh <libdir> <mpv-build-dir>
native/build/repack-aar.sh arm64        # writes app/libs/mpv-android-lib-svp.aar, picked up automatically by Gradle
```

## Offline rendering (transcode once, play anywhere)

`tools/svpflow-render/` renders a file to a new file with the interpolated frames baked in, so any player can show it
without real-time work.

- `build-render-ffmpeg.sh` + `render.sh` (desktop): svpflow on the GPU, piped into the system ffmpeg for `hevc_nvenc`;
  audio, subtitles and chapters are copied. A 23.5 minute 1080p episode renders in about 12 minutes on an RTX 3050.
- `build-android-ffmpeg.sh` + `render-phone.sh` (phone, adb shell or Termux): one arm64 ffmpeg with svpflow and the
  MediaCodec hardware encoder; progress, fps and ETA appear in a notification and in `<output>.status`.
- `rife-phone.sh` (phone): chunked RIFE interpolation with resume and progress. The pipeline works; RIFE itself does not
  yet produce correct frames on GPUs without fp16 storage. Findings and patches are in
  [tools/svpflow-render/RIFE-ON-PHONE.md](../tools/svpflow-render/RIFE-ON-PHONE.md).

## Licence

The shipped native libraries contain no GPL components: FFmpeg is LGPL-3.0-or-later (`--enable-version3` is required by
mbedtls, `--enable-gpl` is off), mpv is built with `-Dgpl=false`. `native/NOTICE` lists everything;
`native/build/verify-license.sh` checks it. The `svpflow` source is original work under LGPL-2.1-or-later and contains
no SVP code, binaries or assets (SVP's behaviour was documented from observation only).

## Status

Done and tested: timing core, filter, GPU engine (matching, cleanup, synthesis), reproducible LGPL build, quality gate,
app-side rate selection and fallback.

Also done: on-device playback with the asynchronous filter (numbers above), offline rendering on desktop and phone.

Still to do: on-device checks of frame-step, variable frame rate and longer thermal runs; tune the scene-cut
threshold on real footage; a faster warp for older GPUs (bilinear or texture sampling, about 160 ms per frame on an
Adreno 512); optionally move block matching to the Qualcomm hardware path; fix RIFE's fp32 path for phone rendering.

Design and plan: `docs/superpowers/specs/2026-12-17-svp-style-frc-design.md`,
`docs/superpowers/plans/2026-12-17-svp-style-frc.md`.
