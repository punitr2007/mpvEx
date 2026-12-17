#!/bin/bash -e
# Usage: repack-aar.sh [arm64] [x86_64]   (default: arm64)
# Writes app/libs/mpv-android-lib-svp.aar = the stock AAR with the native libs of the given ABIs replaced
# by the LGPL build. libplayer.so (JNI glue) and the Java classes are kept from the stock AAR.
. "$(dirname "$0")/env.sh"
ARCHS=${*:-arm64}
STOCK="$REPO_ROOT/app/libs/mpv-android-lib-v0.0.1.aar"; OUT="$REPO_ROOT/app/libs/mpv-android-lib-svp.aar"
STRIP="$ANDROID_SDK_DIR/ndk/$NDK_VERSION/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"
SYS="$ANDROID_SDK_DIR/ndk/$NDK_VERSION/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib"
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
(cd "$T" && unzip -q "$STOCK")
for ARCH in $ARCHS; do
  ABI=$(abi_of "$ARCH"); TRIPLE=aarch64-linux-android; [ "$ARCH" = x86_64 ] && TRIPLE=x86_64-linux-android
  for f in libmpv libavcodec libavformat libavutil libavfilter libavdevice libswscale libswresample; do
    cp -L "$BS/prefix/$ABI/lib/$f.so" "$T/jni/$ABI/$f.so"; "$STRIP" --strip-unneeded "$T/jni/$ABI/$f.so"
  done
  cp "$SYS/$TRIPLE/libc++_shared.so" "$T/jni/$ABI/libc++_shared.so"
done
rm -f "$OUT"; (cd "$T" && zip -qr "$OUT" . -x '.*'); ls -l "$OUT"
