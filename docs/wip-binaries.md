# Binaries that are not in this branch

`wip/motion-integration` contains the source of the app-side motion-smoothing work (the settings screen, the
`MotionManager`, the older Vulkan FRC / RIFE / LSFG experiments and the wiring of the new `svpflow` filter). Prebuilt
third-party binaries are deliberately left out of git (see `.gitignore`):

| Path | What it is | Needed for |
|---|---|---|
| `app/src/main/cpp/ncnn-android-vulkan/ncnn-20260526-android-vulkan/` | prebuilt ncnn (Vulkan) static libraries and headers for every ABI, about 118 MB | the RIFE neural interpolation module (`app/src/main/cpp/CMakeLists.txt`) |
| `app/src/main/cpp/lsfg/liblsfg-android.so`, `app/src/main/jniLibs/arm64-v8a/liblsfg-android.so` | third-party LSFG frame generation library | the LSFG module |
| `app/libs/mpv-android-lib-svp.aar` | libmpv + FFmpeg with the `svpflow` filter, produced by `native/build/repack-aar.sh` | the `svpflow` smooth-motion option; without it Gradle falls back to the stock AAR and the option does nothing |

Without the first two, the native CMake project in `app/build.gradle.kts` cannot be configured, so this branch does not
build on a fresh clone. Put the libraries back where the table says, or remove the `externalNativeBuild` block, to build
without those modules. The clean, always-buildable branch with the svpflow engine, tests and docs is `feature/svpflow`
(see `docs/svpflow.md`).

The `svpflow` integration in this branch: `MotionMethod.SVPFLOW`, `SvpQuality`, the quality and "match display"
settings (`MotionPreferencesScreen.kt`), the `SVPFLOW` case in `MotionManager.applyOptions`, and
`MPVView.applySvpFlow()` (adds `@svp:lavfi=[svpflow=...]` once the source frame rate is known and runs the slow-device
fallback monitor). It compiles and its pure logic is unit tested; on-device results are in `docs/svpflow.md`.
