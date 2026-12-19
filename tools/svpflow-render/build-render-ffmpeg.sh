#!/bin/bash -e
# Builds a release (non-sanitizer) desktop ffmpeg with the svpflow filter, for offline rendering.
# Only decoding, the filter and raw NUT output are included; encoding is left to the system ffmpeg.
. "$(dirname "$0")/../../native/build/env.sh"
SRC="$WORK/host-src"; BUILD="$WORK/render-build"; OUT="$WORK/render-ffmpeg"
[ -d "$SRC/.git" ] || git clone -q --branch n8.1.4 "$BS/deps/ffmpeg" "$SRC"
"$REPO_ROOT/native/build/apply-filter.sh" "$SRC"
mkdir -p "$BUILD" && cd "$BUILD"
[ -f config.h ] || "$SRC/configure" --prefix="$OUT" --disable-everything --disable-doc --disable-ffplay --disable-ffprobe \
  --disable-autodetect --enable-zlib --enable-ffmpeg \
  --enable-decoder=hevc,h264 --enable-parser=hevc,h264 --enable-demuxer=matroska,mov,mpegts \
  --enable-filter=svpflow,format,scale,null --enable-muxer=nut --enable-encoder=rawvideo \
  --enable-protocol=file,pipe
make -j"$JOBS" >/dev/null && make install >/dev/null
echo "$OUT/bin/ffmpeg"
