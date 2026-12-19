#!/bin/bash -e
# Builds an arm64 Android ffmpeg CLI with the svpflow filter and the MediaCodec (NDK) encoders,
# for offline rendering on a phone (adb shell or Termux). One binary: decode, svpflow, HW encode, mux.
. "$(dirname "$0")/../../native/build/env.sh"
API=29
SRC="$WORK/host-src"; BUILD="$WORK/android-render-build"; OUT="$WORK/android-render-ffmpeg"
TC="$ANDROID_SDK_DIR/ndk/$NDK_VERSION/toolchains/llvm/prebuilt/linux-x86_64"
[ -d "$SRC/.git" ] || git clone -q --branch n8.1.4 "$BS/deps/ffmpeg" "$SRC"
"$REPO_ROOT/native/build/apply-filter.sh" "$SRC"
mkdir -p "$BUILD" && cd "$BUILD"
# hevc/h264_mediacodec_encoder_select names the metadata bsfs without the _bsf suffix (FFmpeg 8.1 configure),
# so they are enabled explicitly above.
[ -f config.h ] || "$SRC/configure" --prefix="$OUT" \
  --target-os=android --arch=aarch64 --cpu=armv8-a --enable-cross-compile \
  --cc="$TC/bin/aarch64-linux-android$API-clang" --cxx="$TC/bin/aarch64-linux-android$API-clang++" \
  --nm="$TC/bin/llvm-nm" --ar="$TC/bin/llvm-ar" --ranlib="$TC/bin/llvm-ranlib" --strip="$TC/bin/llvm-strip" \
  --extra-ldflags="-Wl,-z,max-page-size=16384" \
  --disable-everything --disable-doc --disable-ffplay --disable-ffprobe --disable-autodetect \
  --enable-static --disable-shared --enable-zlib --enable-ffmpeg --enable-jni --enable-mediacodec \
  --enable-decoder=hevc,h264,aac,png --enable-parser=hevc,h264,aac,png \
  --enable-demuxer=matroska,mov,mpegts,image2,concat --enable-muxer=matroska,mp4,nut,null,image2 \
  --enable-encoder=hevc_mediacodec,h264_mediacodec,rawvideo,wrapped_avframe,png \
  --enable-bsf=extract_extradata,hevc_metadata,h264_metadata,h264_mp4toannexb,hevc_mp4toannexb,aac_adtstoasc \
  --enable-filter=svpflow,format,scale,null,fps --enable-protocol=file,pipe
make -j"$JOBS" >/dev/null && make install >/dev/null
"$TC/bin/llvm-strip" "$OUT/bin/ffmpeg"
echo "$OUT/bin/ffmpeg"
