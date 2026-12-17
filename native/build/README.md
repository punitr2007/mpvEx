# Native libraries (libmpv, FFmpeg, svpflow filter)

mpvEx ships its own build of libmpv 0.42 and FFmpeg 8.1.4 with an extra video filter,
`svpflow` (source in `native/svpflow/src`). This directory rebuilds them.

## Licence

* FFmpeg: configured **without** `--enable-gpl` and **with** `--enable-version3`
  (required by mbedtls for TLS), so the FFmpeg libraries are **LGPL-3.0-or-later**.
* mpv: built with `-Dgpl=false` (LGPL-2.1-or-later).
* libplacebo LGPL-2.1+, shaderc Apache-2.0, dav1d BSD-2, libass ISC, FreeType FTL, harfbuzz MIT.
* All FFmpeg and mpv libraries are shared (`.so`) so they can be replaced by the user.
* `svpflow` is original code under LGPL-2.1-or-later. It contains no SVP code or assets.
* `./verify-license.sh` checks all of this on built libraries; run it before every release.

If the LGPL build ever breaks, falling back to GPL-3.0 changes the licence of the whole app
(Apache-2.0 can be relicensed into GPL-3.0, not the reverse). That is a product decision.

## Rebuild

Requirements: Android SDK with NDK 28.2.13676358, `meson`, `ninja`, `nasm`, `autoconf`, `libtool`,
`pkg-config`, `gperf`, `git`, `wget`, Python 3 with `jinja2`.

    native/build/build-libs.sh arm64            # add --clean to rebuild FFmpeg and mpv
    native/build/build-libs.sh x86_64           # debug/emulator only
    native/build/verify-license.sh $WORK/src/buildscripts/prefix/arm64-v8a/lib \
                                   $WORK/src/buildscripts/deps/mpv/_build-arm64
    native/build/repack-aar.sh arm64 x86_64     # writes app/libs/mpv-android-lib-svp.aar

`WORK` (default `~/Local_Codebase/Projects/libmpv-build`) holds 2 to 3 GB of sources and build output.
The scripts check out the community build scripts (jarnedemeulemeester/libmpv-android, commit
`89ed62f`), apply `buildscripts.patch` (Vulkan, shaderc, `-Dgpl=false`, no `--enable-gpl`, NDK and
FFmpeg pins) and build. To replace a library in an installed app, rebuild and repack as above.

## Why these pins

The stock AAR's `libplayer.so` (JNI glue) is linked against FFmpeg 8 symbol versions
(`LIBAVCODEC_62`); FFmpeg 9.x does not load. Every library is 16 KB page aligned.
armeabi-v7a is not built; the stock AAR's v7a libraries are left untouched and the filter is not available there.
