#!/bin/bash -e
# Usage: apply-filter.sh <ffmpeg-source-dir>
# Copies native/svpflow/src/*.c|*.h into libavfilter/ and registers the filter. Idempotent.
FF=${1:?ffmpeg dir}; SRC="$(cd "$(dirname "$0")/../svpflow/src" && pwd)"
cp "$SRC"/*.c "$SRC"/*.h "$FF/libavfilter/" 2>/dev/null || cp "$SRC"/*.c "$FF/libavfilter/"
objs=$(cd "$SRC" && ls *.c | sed 's/\.c$/.o/' | tr '\n' ' ')
if ! grep -q "ff_vf_svpflow" "$FF/libavfilter/allfilters.c"; then
  sed -i 's|^extern const FFFilter ff_vf_fps;|&\nextern const FFFilter ff_vf_svpflow;|' "$FF/libavfilter/allfilters.c"
fi
sed -i '/CONFIG_SVPFLOW_FILTER/d' "$FF/libavfilter/Makefile"
sed -i "s|^OBJS-\$(CONFIG_FPS_FILTER) .*|&\nOBJS-\$(CONFIG_SVPFLOW_FILTER) += $objs|" "$FF/libavfilter/Makefile"
grep -q "CONFIG_SVPFLOW_FILTER" "$FF/libavfilter/Makefile" && grep -q ff_vf_svpflow "$FF/libavfilter/allfilters.c" && echo "svpflow registered ($objs)"
