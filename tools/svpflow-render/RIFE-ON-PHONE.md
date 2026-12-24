# RIFE on an Android phone: status and findings

Last worked on 2026-12-20. Goal: render RIFE-quality interpolation (like REAL Video Enhancer's rife-4.26 output)
on the phone itself, as an offline transcode, starting with a Xiaomi Mi A2.

## Update 2026-12-24: works on the iQOO Neo 10R

The Adreno 735 has fp16 storage, so RIFE's normal path works: correct frames, no reboot. nihui's build with RIFE 4.6 through
`rife-phone.sh` turned 10 s of 1080p24 film into 48 fps in 185 s (18.5x slower than real time, much of it PNG
files). `rife-phone.sh` now defaults to 48 fps and RIFE 4.6 and no longer forces fp32, which is black everywhere. The rest of
this file is about the Mi A2.

## Where things are

| What | Where |
|---|---|
| Chunked render script (works end to end; RIFE output is the open problem) | `tools/svpflow-render/rife-phone.sh` |
| Android ffmpeg with svpflow, MediaCodec, PNG, image2, concat | `tools/svpflow-render/build-android-ffmpeg.sh` |
| svpflow phone render with progress notification | `tools/svpflow-render/render-phone.sh` |
| RIFE source patches and build shims | `tools/svpflow-render/rife-patches/` |
| Build tree (outside the repo) | `~/Local_Codebase/Projects/libmpv-build/rife-android/` |
| On the phone | `/data/local/tmp/` (`rffmpeg`, `rife-phone.sh`, `render-phone.sh`, `rife/` with binaries and models) |

Build tree contents:
- `rife-ncnn-vulkan/`: TNTwise fork (has models up to rife-v4.26), patched (`tntwise-rife-ncnn-vulkan.patch`).
- `rife-upstream/`: nihui original (models up to rife-v4.6, bundles ncnn from 2022-07-28), patched with the
  same switches plus debug output (`nihui-rife-ncnn-vulkan-debug.patch`).
- `ncnn-20261020-android-vulkan/`, `ncnn-20260113-android-vulkan/`, `ncnn-20240410-android-vulkan/`: ncnn releases.
- `build/` (fork against ncnn 20260113), `build-20240410/`, `build-host/` (fork, PC, system ncnn 20261020),
  `build-up-host/` (nihui, PC), `build-up-android/` (nihui, arm64).
- `hashshim.cpp`/`.o`: supplies `std::__ndk1::__hash_memory`, which ncnn 20261020 needs and NDK 28 lacks.
- `libwebpneon.a`: libwebp's `*_neon.c` files; libwebp's CMake drops them when cross-compiling but still calls them.
- `glslang-shim*/`: lets the fork's CMake find glslang in the newer `glslang-targets.cmake` layout.

## Test device

Xiaomi Mi A2, Snapdragon 660, Adreno 512 (driver V@415, 2020), 3.7 GB RAM, Android 10 (HavocOS).
ncnn reports `fp16-p/s/u/a=1/0/0/0`: fp16 packed arithmetic yes, fp16 storage no; int8 storage yes.

## Findings

1. **Phone reboots from running out of memory.** RIFE 4.25-lite or 4.26 at full 1080p, or the default batch mode
   `-j 1:2:2` (two frames in flight), rebooted the phone three times (seen as adb disconnects; uptime and
   `sys.boot.reason=reboot` confirmed it). RIFE 4.26 with `-u` (UHD mode, flow at half resolution) and `-j 1:1:1`
   survives, with MemAvailable dropping from about 1.5 GB to 80 MB.
2. **fp16 does not work on the Adreno 512.** With default options, ncnn fails `vkCreateComputePipelines` with
   result 5 for some layer. Same with ncnn 20261020, 20260113, 20240410 and the 2022 ncnn nihui bundles. Turning
   off pack8, the packing layout or int8 storage does not help; only turning off fp16 storage avoids it.
3. **With fp16 storage off, RIFE outputs black frames.** This also happens on the PC (RTX 3050), in both the fork and
   nihui's original, so it is a RIFE/ncnn bug, not the phone. On the PC:
   - default: correct (mean luma 76, same as the source)
   - `RIFE_NO_INT8=1`: correct
   - `RIFE_NO_FP16=1`, with or without `RIFE_NO_INT8=1`: black
   - `RIFE_FP16_PACKED_ONLY=1`: black
   - CPU (`-g -1`): correct (nihui build; the fork's CPU path segfaults)
4. **Where the fp32 path goes wrong** (traced with `RIFE_DEBUG=1` in the nihui build on the PC):
   - `in0_gpu_padded` after preprocessing: correct (0 to 0.996).
   - timestep blob: correct (0.5).
   - flownet `out0`: correct (0 to 0.978).
   - final `out` after the postproc shader: unscaled values (about 0.2 mid-image instead of about 200), so the
     postproc shader's `* 255 + 0.5` never reaches the result.

   Allocating `out_gpu` before the network runs (allocator-reuse theory) did NOT fix it.

   Next suspects:
   - whether `rife_postproc` actually runs in fp32 mode (pipeline creation, dispatch size);
   - the `static spirv` caches being compiled with different macros than the blob types;
   - `record_clone(out_gpu, out, opt)` downloading a different buffer.

   Suggested next step: clone `out_gpu` right after `record_pipeline(rife_postproc, ...)` into a debug Mat, and
   check the postproc shader's macro set (print `NCNN_fp16_storage` and `NCNN_int8_storage` via a test shader).
5. **The fork had its own bug:** it compiled the pack8 warp shader whenever fp16 packed was available, which fails
   on GPUs without fp16 storage. Patched to require fp16 storage too.
6. **RIFE skips the network for frames exactly on a source frame** (timestep 0 copies the input). For 24 to 60 fps,
   about 4 of 5 output frames need inference.
7. **Speed numbers are not valid yet:** about 0.58 s per frame for RIFE 4.26 `-u`, and 0.42 to 0.68 s for 4.6, were
   measured while the output was black.

## Patched switches (environment variables)

| Variable | Effect |
|---|---|
| `RIFE_NO_FP16=1` | fp16 packed and storage off (needed on Adreno 512; currently gives black output) |
| `RIFE_NO_INT8=1` | int8 storage off |
| `RIFE_NO_PACK8=1`, `RIFE_NO_PACKING=1`, `RIFE_FP16_PACKED_ONLY=1` | diagnostics (nihui build only) |
| `RIFE_SCALE=<src_fps/out_fps>` | exact timing in `-n` mode, so chunks can overlap by one frame (used by `rife-phone.sh`) |
| `RIFE_DEBUG=1` | prints blob statistics (nihui debug build only) |

## Chunked pipeline (rife-phone.sh)

Verified on a 6 s clip (`CHUNK=60`):
- 361 frames at 60 fps with audio;
- chunk seams fall on correct source frames;
- resume works (finished chunks are skipped);
- concat paths fixed (relative to the list file).

Temporary PNGs exist for one chunk at a time, about 0.5 GB at 120 frames per chunk.

Usage: `CHUNK=120 nohup sh rife-phone.sh in.mp4 out.mkv 60 rife-v4.26 > rife.log 2>&1 &`

## Other measurements (same phone)

- svpflow (`render-phone.sh`): 1080p24 to 60 fps at 4.3 output fps, 0.0715x real time. The 134 s music video took
  31 min 21 s. The warp stage dominates at about 160 ms per frame.
- Hardware HEVC encoding at 1080p: 38 fps. H.264 1080p decoding: 204 fps.

## Options if the fp32 bug cannot be fixed

- Run RIFE on the phone's CPU (nihui build `-g -1` gives correct output). Speed is not measured yet; probably
  seconds per frame.
- Use a phone whose GPU has fp16 storage (done: iQOO Neo 10R, see the update above).
- Render RIFE on the PC with REAL Video Enhancer's backend (TensorRT on the RTX 3050) and copy the result to the phone.
