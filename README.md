![banner](fastlane/metadata/android/en-US/images/featureGraphic.png)

# mpvExtended
[![GitHub release (latest SemVer)](https://img.shields.io/github/v/release/marlboro-advance/mpvex.svg?logo=github&label=GitHub&cacheSeconds=3600)](https://github.com/marlboro-advance/mpvex/releases/latest)
[![GitHub all releases](https://img.shields.io/github/downloads/marlboro-advance/mpvex/total?logo=github&cacheSeconds=3600)](https://github.com/marlboro-advance/mpvex/releases/latest)


**mpvExtended is a fork of [mpv-android](https://github.com/mpv-android/mpv-android), built on the libmpv library. It aims
to combine the powerful features of mpv with an easy to use interface and additional
features.**

- Simpler and Easier to Use UI
- Material3 Expressive Design
- Advanced Configuration and Scripting
- Enhanced Playback Features
- Picture-in-Picture (PiP)
- Background Playback
- High-Quality Rendering
- Network Streaming
- File Management
- Completely free and open source and without any ads or excessive permissions
- Media picker with tree and folder view modes
- External Subtitle support
- Zoom gesture
- External Audio support
- Search Functionality
- SMB/FTP/WebDAV support
- Custom Playlist management support

**This project is still in development and is expected to have bugs. Please report any bugs you find in
the [Issues](https://github.com/marlboro-advance/mpvEx/issues) section.**

---

## Installation

### Stable Release
Download the latest stable version from the [GitHub releases page](https://github.com/marlboro-advance/mpvEx/releases).

[![Download Release](https://img.shields.io/badge/Download-Release-blue?style=for-the-badge)](https://github.com/marlboro-advance/mpvEx/releases)

Or you can get the stable releases here

[<img src="https://gitlab.com/IzzyOnDroid/repo/-/raw/master/assets/IzzyOnDroidButtonGreyBorder_nofont.png" height="50" alt="Get it at IzzyOnDroid">](https://apt.izzysoft.de/packages/app.marlboroadvance.mpvex)

### Preview Builds
For testing purposes only

[![Download Preview Builds](https://img.shields.io/badge/Download-Preview%20Builds-red?style=for-the-badge)](https://marlboro-advance.github.io/mpvEx/)

---

## Showcase
<div class="image-row" align="center">
  <img src="/fastlane/metadata/android/en-US/images/phoneScreenshots/player.png" width="98%" />
</div>

<div class="image-row" align="center" justify-content="space-between">
  <img src="/fastlane/metadata/android/en-US/images/phoneScreenshots/folderscreen.png" width="23.5%"/>
  <img src="/fastlane/metadata/android/en-US/images/phoneScreenshots/videoscreen.png" width="23.5%"/>
  <img src="/fastlane/metadata/android/en-US/images/phoneScreenshots/about.png" width="23.5%"/>
  <img src="/fastlane/metadata/android/en-US/images/phoneScreenshots/pip.png" width="23.5%"/>
</div>

<div class="image-row" align="center">
  <img src="/fastlane/metadata/android/en-US/images/phoneScreenshots/framenavigation.png" width="48.5%" />
  <img src="/fastlane/metadata/android/en-US/images/phoneScreenshots/chapters.png" width="48.5%" />
</div>

---

## Building

### Prerequisites

- JDK 17
- Android SDK with build tools 34.0.0+
- Git (for version information in builds)

### APK Variants

The app generates multiple APK variants for different CPU architectures:

- **universal**: Works on all devices (larger size)
- **arm64-v8a**: Modern 64-bit ARM devices (recommended for most users)
- **armeabi-v7a**: Older 32-bit ARM devices
- **x86**: Intel/AMD 32-bit devices
- **x86_64**: Intel/AMD 64-bit devices

---

## Releases

### Setting Up Release Signing

To enable automatic signing for release builds in GitHub Actions, you need to configure the
following secrets in your GitHub repository:

1. Navigate to your repository on GitHub
2. Go to **Settings** → **Secrets and variables** → **Actions**
3. Add the following repository secrets:

| Secret Name              | Description                                          |
|--------------------------|------------------------------------------------------|
| `SIGNING_KEYSTORE`       | Base64-encoded keystore file (`.jks` or `.keystore`) |
| `SIGNING_KEY_ALIAS`      | The alias name used when creating the keystore       |
| `SIGNING_STORE_PASSWORD` | Password for the keystore file                       |
| `KEY_PASSWORD`           | Password for the key (can be same as store password) |

#### Encoding Your Keystore

To encode your keystore file to base64:

**Linux/macOS:**

```bash
base64 -i your-keystore.jks | tr -d '\n' > keystore.txt
```

**Windows (PowerShell):**

```powershell
[Convert]::ToBase64String([IO.File]::ReadAllBytes("your-keystore.jks")) | Out-File -FilePath keystore.txt -NoNewline
```

Copy the contents of `keystore.txt` and paste it as the value for the `SIGNING_KEYSTORE` secret.

### Creating a Release

1. Update `versionCode` and `versionName` in `app/build.gradle.kts`
2. Commit the changes
3. Create and push a tag:
   ```bash
   git tag -a v1.0.0 -m "Release version 1.0.0"
   git push origin v1.0.0
   ```
4. GitHub Actions will automatically build, sign, and create a draft release

### Creating a Preview Release

1. Create and push a preview tag:
   ```bash
   git tag -a v1.0.0-preview.1 -m "Preview release"
   git push origin v1.0.0-preview.1
   ```
2. GitHub Actions will create a pre-release automatically

---

## Acknowledgments

- [mpv-android](https://github.com/mpv-android)
- [mpvKt](https://github.com/abdallahmehiz/mpvKt)
- [Next player](https://github.com/anilbeesetti/nextplayer)
- [Gramophone](https://github.com/FoedusProgramme/Gramophone)

---

## Support the Project <img src="https://raw.githubusercontent.com/Tarikul-Islam-Anik/Animated-Fluent-Emojis/master/Emojis/Smilies/Heart%20with%20Ribbon.png" alt="Heart with Ribbon" width="25" height="25" />

If you find mpvExtended useful, consider supporting the development:

[![UPI](https://img.shields.io/badge/UPI-aadiinarvekar@upi-blue?style=for-the-badge&logo=google-pay&logoColor=white)](upi://pay?pa=aadiinarvekar@upi)

---
## Star History <img src="https://raw.githubusercontent.com/Tarikul-Islam-Anik/Animated-Fluent-Emojis/master/Emojis/Travel%20and%20places/Star.png" alt="Star" width="25" height="25" />

<a href="https://www.star-history.com/#marlboro-advance/mpvEx&type=date&legend=top-left">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://api.star-history.com/svg?repos=marlboro-advance/mpvEx&type=date&theme=dark&legend=top-left" />
   <source media="(prefers-color-scheme: light)" srcset="https://api.star-history.com/svg?repos=marlboro-advance/mpvEx&type=date&legend=top-left" />
   <img alt="Star History Chart" src="https://api.star-history.com/svg?repos=marlboro-advance/mpvEx&type=date&legend=top-left" />
 </picture>
</a>

## Smooth motion (svpflow, work in progress)

Films are 24 frames per second, so pans and fast action look choppy on a phone screen. **svpflow** creates the missing
frames on the phone's GPU while you watch: 24 fps film plays at 48 fps. It follows motion the way SVP (SmoothVideo Project)
does, but it is original code and contains nothing from SVP.

- Runs inside libmpv, before subtitles and the on-screen display are drawn, so those stay sharp.
- Needs no root, no custom GPU driver and no internet connection.
- Turns itself off, with a message, if a phone cannot keep up; the video then plays normally.
- Can also convert a video once into a new file that any player can play.

> **This branch** (`feature/svpflow`) holds the engine, its tests, the build scripts and the converters, and builds from a
> fresh clone. The app's settings screen and player wiring are on
> [`wip/motion-integration`](../../tree/wip/motion-integration), so the steps under "Use it" need an app built from there.

### Use it

1. Open **Settings > Motion Smoothing & Enhancements** and switch on **Enable Motion Smoothing**.
2. Set **Smoothing Engine** to **Smooth Motion (GPU, before rendering)**.
3. Set **Quality** to **Medium**. *High* looks slightly better but is too slow for live playback on the phone tested.
4. If the phone has a 144 Hz screen, set it to 144 Hz in the phone's own display settings: 48 fps then gets exactly three
   refreshes per frame. At 120 Hz it still works, slightly less evenly.

Hardware decoding must be on, and the phone needs Vulkan 1.1. When a video opens, a short message shows the conversion, for
example `Smooth motion: 23.976 → 47.95 fps`.

| Video | Plays at |
|---|---|
| 23.976, 24 fps film, screen offers 144 Hz | 47.95, 48 fps (every second frame is an original) |
| 23.976, 24 fps film, 60/90/120 Hz screens | 59.94, 60 fps |
| 25 fps | 62.5 fps (50 fps if a screen mode divides evenly) |
| 29.97, 30 fps | 59.94, 60 fps |
| faster than 31 fps | unchanged |

### How it works

```
video decoder ──> svpflow ──────────────────────────────────────────> mpv renderer ──> + subtitles ──> screen
(MediaCodec)      1 shrink   2 find motion   3 clean up   4 choose   5 draw
```

For every pair of film frames, svpflow runs these steps as Vulkan compute shaders:

1. **Shrink.** Build smaller copies of both frames, so large movements become small ones.
2. **Find motion.** Match blocks of the picture between the two frames, from the smallest copy to the largest, refined to a
   quarter of a pixel. Done forward and backward.
3. **Clean up.** Replace stray vectors by the median of their neighbours, and detect scene cuts, which are never blended.
4. **Choose.** For each 4x4 tile, compare the vectors of its own block and the four neighbours over a 12x12 area and keep the
   one under which both frames agree best.
5. **Draw.** Move both frames along the chosen motion to the in-between moment and mix them. Where neighbouring tiles
   disagree, their results overlap smoothly.

The GPU works on the next pair while mpv shows the current frames, at the cost of one film frame of delay. That delay is
included in the timestamps, so sound stays in sync.

### What was improved, and by how much

**Picture quality.** To score it on real film, every second frame was removed and rebuilt, then compared with the original
(134 frames, 1080p; `tools/frc-eval/film_eval.py` repeats the check on your own video):

| Method | Match to the real frame (higher is better) | Error in the worst 1% of the picture (lower is better) |
|---|---|---|
| Plain blend of two frames | 26.5 dB | 66 |
| svpflow, first version | 27.6 dB | 74 |
| **svpflow now, medium** | **29.9 dB** | **58** |
| **svpflow now, high** | **30.6 dB** | **54** |
| RIFE 4.6 (neural network, not real time here) | 32.2 dB | 44 |

**Problems found and fixed**, measured on an iQOO Neo 10R (Snapdragon 8s Gen 3, Adreno 735):

| Problem | Cause | Fix | Result |
|---|---|---|---|
| 157 dropped frames in 10 s | the player waited for the GPU on every frame | send the work and collect it one frame later | 12 drops, all at the start |
| Torn, blocky edges on film | each 4x4 tile chose its motion from only 4 pixels; tiles without a match were copied unmoved | step 4 and the overlap in step 5 above | worst-area error 74 to 54 |
| Visible artifacts at 60 fps | 4 of 5 frames were generated | 48 fps: every second frame is an original, and half the GPU work | fewer generated frames |
| Too slow inside the app | more work than needed | match every second row, simpler sampling, 8-point comparison | motion search time halved, score unchanged |
| Smoothing switched itself off at random | the phone saw short bursts of work and lowered the GPU clock | raise the clock briefly once per film frame, then hand control straight back | 9 of 9 openings hold 48 fps |
| Drops when a video opens | the app added the filter twice | leave an identical filter running (app wiring, other branch) | 44 drops to between 0 and 22, in the first second |

The latest full run, 2 minutes of 1080p film at medium quality: 48.0 fps, 22 drops in the first second and none after it,
sound in sync.

### Known limits

- Very fast motion can still smear or break up. Slow zooms are slightly softer than a plain blend.
- Checked in the app on one phone only. Runs longer than 4 minutes, battery use, 4K and HDR have not been measured.
- Older GPUs are too slow for live playback: a Xiaomi Mi A2 (Adreno 512) converted 24 to 60 fps at 0.07x real time with an earlier version.

### Convert a video to a new file

`tools/svpflow-render/` holds the scripts. The phone scripts run over adb or in Termux and show progress in a notification.

| Script | Runs on | Speed measured |
|---|---|---|
| `render.sh` | PC with an NVIDIA GPU | 23.5 minute 1080p episode to 59.94 fps in 12 minutes (RTX 3050) |
| `render-phone.sh` | phone | 10 s clip to 48 fps in 13 s, high quality (iQOO Neo 10R) |
| `rife-phone.sh` | phone with an Adreno 7xx GPU | 10 s clip to 48 fps in 185 s with RIFE 4.6: best picture, short clips only |

### Build and test

```sh
native/build/build-libs.sh arm64 && native/build/repack-aar.sh arm64      # libmpv + FFmpeg with svpflow
sh gradlew :app:assembleStandardDebug

make -C native/svpflow/tests check-gpu-init check-match check-clean check-synth      # engine tests, no phone needed
tools/svpflow-render/build-render-ffmpeg.sh                                          # once, for the film check below
python tools/frc-eval/film_eval.py movie.mkv 600 medium                               # rebuild dropped frames from second 600 on
```

[docs/svpflow.md](docs/svpflow.md) has the engineering details, `native/svpflow/BENCH.md` every measurement, and
[tools/svpflow-render/RIFE-ON-PHONE.md](tools/svpflow-render/RIFE-ON-PHONE.md) the RIFE notes.

## Native libraries and licence

mpvEx ships its own build of libmpv and FFmpeg that contains an extra video filter, `svpflow`
(motion-compensated frame rate conversion on the GPU, `native/svpflow/`). These libraries are built
**without GPL components**: FFmpeg is LGPL-3.0-or-later (built without `--enable-gpl`), mpv is built with
`-Dgpl=false` (LGPL-2.1-or-later). They are shared libraries, so you can replace them with your own
build. `native/NOTICE` lists every bundled library and licence, and `native/build/README.md` explains how
to rebuild and swap them (`native/build/build-libs.sh`, `native/build/verify-license.sh`).

