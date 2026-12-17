#!/bin/bash -e
# Builds a minimal host ffmpeg (ASan) containing the svpflow filter, for tests. Output: $WORK/host-ffmpeg/bin/ffmpeg
. "$(dirname "$0")/../../build/env.sh"
SRC="$WORK/host-src"; BUILD="$WORK/host-build"; OUT="$WORK/host-ffmpeg"
[ -d "$SRC/.git" ] || git clone -q --branch n8.1.4 "$BS/deps/ffmpeg" "$SRC"
"$REPO_ROOT/native/build/apply-filter.sh" "$SRC"
mkdir -p "$BUILD" && cd "$BUILD"
[ -f config.h ] || "$SRC/configure" --prefix="$OUT" --disable-everything --disable-doc --disable-ffplay --disable-ffprobe \
  --disable-x86asm --disable-autodetect --toolchain=gcc-asan \
  --enable-ffmpeg --enable-filter=svpflow,showinfo,testsrc2,setpts,fps,format,null,scale,buffer,buffersink \
  --enable-indev=lavfi --enable-demuxer=lavfi,rawvideo --enable-muxer=framecrc,null,rawvideo \
  --enable-protocol=pipe,file --enable-encoder=rawvideo --enable-decoder=rawvideo,wrapped_avframe --enable-encoder=wrapped_avframe
make -j"$JOBS" >/dev/null && make install >/dev/null
echo "$OUT/bin/ffmpeg"
