#!/bin/bash
# Usage: verify-license.sh <libdir> [<mpv-build-dir>]
# Fails (non-zero) if the native libraries are not an LGPL build, are not
# 16 KB aligned, or lack the svpflow filter / Vulkan context.
set -u
LIB=${1:?libdir}; MPVBUILD=${2:-}
NM=${NM:-llvm-readelf}; command -v "$NM" >/dev/null || NM=readelf
fail=0; bad() { echo "FAIL: $*"; fail=1; }

AVU="$LIB/libavutil.so"
[ -e "$AVU" ] || { echo "FAIL: $AVU missing"; exit 1; }
strings "$AVU" | grep -q "LGPL version 3 or later" || bad "libavutil does not report 'LGPL version 3 or later'"
if strings "$AVU" | grep -Eq "(^|[^L])GPL version [23] or later"; then bad "libavutil reports a GPL licence"; fi

if [ -n "$MPVBUILD" ]; then
  python3 - "$MPVBUILD/meson-info/intro-buildoptions.json" <<'P' || bad "mpv option gpl is not false"
import json,sys
opts={o['name']:o['value'] for o in json.load(open(sys.argv[1]))}
sys.exit(0 if opts.get('gpl') is False else 1)
P
fi

for f in "$LIB"/lib{mpv,avcodec,avformat,avutil,avfilter,swscale,swresample,avdevice}.so; do
  [ -e "$f" ] || { bad "$f missing"; continue; }
  al=$($NM -lW "$f" | awk '/LOAD/{print $NF}' | sort -u | tr '\n' ' ')
  [ "$al" = "0x4000 " ] || bad "$(basename "$f") LOAD alignment is [$al], want 0x4000"
done
strings "$LIB/libavfilter.so" | grep -q svpflow || bad "svpflow missing from libavfilter.so"
strings "$LIB/libmpv.so" | grep -q androidvk || bad "androidvk missing from libmpv.so"
[ $fail -eq 0 ] && echo "PASS: LGPL, 16KB aligned, svpflow + androidvk present"
exit $fail
