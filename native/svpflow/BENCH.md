# svpflow benchmarks

All numbers are milliseconds per frame, 1080p, from `native/svpflow/tests/bench_transfer`
(upload into a host-mapped slot, compute copy slot to slot, download), 300 iterations after 20 warm-up.

## Task 5: transfer path (go/no-go: at most 3 ms transfer per output frame)

Reference device: iQOO Neo 10R, Snapdragon 8s Gen 3, Adreno 735, Android 17 (driver build fbaa41a131).

| Format | Memory pref | upload | GPU copy | download | total (p95) |
|---|---|---|---|---|---|
| NV12 | auto (cached+coherent) | 0.59 | 1.10 | 0.62 | 2.31 (3.37) |
| NV12 | coherent only | 0.66 | 1.12 | 0.70 | 2.48 (3.36) |
| NV12 | cached | 0.54 | 1.10 | 0.59 | 2.23 (3.24) |
| P010 | auto | 0.82 | 1.30 | 0.88 | 3.00 (4.42) |

Per output frame at 23.976 to 59.94 (uploads at 24 Hz, downloads at 60 Hz): NV12 about
0.4 x 0.59 + 0.62 = 0.86 ms; P010 about 0.4 x 0.82 + 0.88 = 1.2 ms. **Gate passed: well under 3 ms.**
(The compute copy is only the benchmark's stand-in for GPU work and is not transfer cost.)

On the phone all three memory preferences behave alike: the driver's host-visible memory is
cached and coherent. Not so on desktop, where reading back from non-cached host memory cost
182 ms per frame against 0.19 ms from cached memory (RTX 3050 / RADV, same code). The engine therefore
prefers cached+coherent memory, then cached, then device-local coherent, and `SVPFLOW_XFER`
(`auto|coherent|cached`) overrides it for experiments.

`AHardwareBuffer` import was not built: the staging path already passes the gate, and it would not
remove a copy (decoded frames arrive in mpv-owned memory, not in our buffers). Revisit only if
later measurements (Task 8) show transfer as a bottleneck.

## Task 6: motion analysis (pyramid + hierarchical block matching, forward and backward)

`bench_analyse`: 1080p NV12, one new frame per call (one pyramid build, matching in both directions),
200 iterations with the GPU kept busy (frames pre-generated; an idle GPU downclocks and reads 3x slower).
Reference device as above. Medium quality = 3 pyramid levels (16x16 blocks at 1/4 and 1/2 resolution,
8x8 at full resolution, half-pixel refinement at the finest).

| Version | mean | p95 | per stage (ms, one direction) |
|---|---|---|---|
| first working version | 28.2 | 29.3 | coarse exhaustive 5.2, L1 1.8, L0 6.1 (pyramid 0.28 total) |
| + 64-thread workgroup per coarse block, early-exit SAD | 15.6 | 17.3 | coarse 1.6, L1 1.7, L0 3.5-3.7 |

Both versions give exactly the CPU reference's vectors on all test cases (100% of blocks on the
desktop GPU and on Adreno 735). Quality low and high cost about the same as medium because the
finest level dominates.

Budget note: analysis runs once per source frame (24 per second), so 15.6 ms is about 37% of a GPU
second. Task 8 adds roughly 48 synthesis passes per second. The plan's stretch target (analysis under
4 ms) was not reached with the plain shader; the next step is the hardware block matcher
(`VK_QCOM_image_processing`, `textureBlockMatch` = 1.0 on this phone), scheduled after the pipeline
works end to end. Other options if needed: compute the backward field only to level 1 (saves ~3.3 ms),
cache the source block in registers, subsample SAD at coarse levels.

## On-device pipeline and playback (2026-12-19)

`bench_pipeline` runs the filter's per-source-frame work at 23.976 to 59.94 (upload, analyse, clean, 2.5 x synthesize +
download), 1080p NV12, on the reference phone. Budget: 41.7 ms per source frame.

| Version | analyse | clean | synth per frame | total per source frame |
|---|---|---|---|---|
| first on-device measurement | 27.9 | 13.2 | 9.9 | 69.8 |
| confidence pass without per-thread arrays (10.5 to 1.2 ms GPU) | 28.5 | 4.4 | 9.9 | 61.5 |
| medium: search to half resolution + light full-resolution pass | 17.0 | 4.1 | 10.4 | 50.1 |
| selection on 4x4 groups, bilinear chroma warp | 16.1 | 3.5 | 6.4 | **38.3** |

Results stay identical to the CPU reference (100% of blocks) and the quality gate holds; the only miss is the
near-static zoom clip at 30 fps, where svpflow trails blend by 0.0023 SSIM (tolerance 0.002) while beating it on
temporal consistency.

Playback in the app (Ben10 episode, MPEG-TS, 23.976 fps): the filter activates and mpv reports 59.9 fps output, but
about 28 frames per second are dropped, so the slow-device fallback turns it off after about 10 s. Control runs on the
same phone: no motion smoothing 0 drops in 30 s; the app's CPU blend filter at 60 fps 10 drops in 30 s. Cause: the
filter does its GPU work synchronously inside mpv's filter step (about 38 ms per source frame) and then emits 2-3 frames
at once, already late. Next step: asynchronous pipelining (submit without waiting, emit the previous interval's frames
while the GPU works on the next), then the image/sampler or QCOM block-match path for more headroom.

## Pipelined (asynchronous) filter: on-device playback (2026-12-19)

The filter now records one GPU submission per source interval (analysis, cleanup, a GPU pack pass that replaced the
host round trip, and synthesis of every in-between frame into its own output slot) and returns without waiting. The
next source frame collects the finished frames, which had a whole source interval to complete. One source frame of
added latency; timestamps unchanged. The asynchronous interval produces byte-identical frames to the step-by-step path
(`test_synth`, `test_async_interval_matches_sync`).

Playback in the app, Ben10 episode (1080p H.264 MPEG-TS, 23.976 fps), medium quality, iQOO Neo 10R:

| | output | dropped frames | A-V |
|---|---|---|---|
| synchronous filter (before) | 59.9 fps | 157 within 10 s, fallback switched it off | |
| pipelined filter | 59.94 fps | 12, all in the first 5 s, then none for the rest of the minute | +0.00001 s |

Note on benchmarks: GPU timings of the same work vary between 38 and 85 ms per source frame from run to run on this
phone when the benchmark runs in the background; the governor clocks the GPU differently than during foreground
playback, so in-app playback is the measurement that counts.

Deployment note: builds made with `-Pandroid.injected.build.abi=arm64-v8a` are test-only and carry a lower version
code; install them with `adb install -r -d -t`.

Longer run, same settings: after 4 minutes of continuous playback, 13 dropped frames in total (one more than after the
first minute), 59.94 fps, A-V +0.00001 s. Hottest thermal zone 65.8 C, Android thermal status 1 (light); no throttling
effect on playback was seen.

## 48 fps, film quality and the GPU clock (2026-12-24)

Film quality, luma, 134 frames in three clips of 1080p24 film, every second frame dropped and rebuilt at t = 0.5:

| Engine | PSNR | SSIM (8x8 blocks) | mean error of the worst 1% of blocks |
|---|---|---|---|
| blend | 26.48 | 0.8232 | 66.2 |
| before: 4-pixel selection, unmoved copy where no vector fits (high) | 27.58 | 0.8644 | 73.8 |
| 12x12 selection over neighbouring blocks, overlapped warp (high) | 30.65 | 0.9069 | 53.8 |
| + every second matching row, bilinear warp, 8 points (high) | 30.60 | 0.9070 | 53.9 |
| same, medium | 29.93 | 0.8980 | 57.8 |
| RIFE 4.6 (full resolution) | 32.18 | 0.9193 | 44.1 |

GPU clock, `bench_pipeline` medium, same phone and minute, cool (battery 33 C):

| Power control | total per source frame (three runs) | late frames of 24 |
|---|---|---|
| normal governor | 73.5 / 63.8 / 42.3 ms | 7 / 6 / 7 |
| held off (sticks after a crash, not used) | 39.6 / 38.6 / 35.0 ms | 1 / 0 / 0 |

Pulsed off and on once per 40 ms (what `boost_clock()` does), 60 frames: 39.6 ms and 0 late, against 64.3 ms and 11 late.

Tried and dropped: reading four pixels per 32-bit load in the matching and warp shaders. Results were identical but the
Adreno 735 ran them slower (half-resolution matching pass 3.5 to 6.3 ms).
