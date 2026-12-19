#!/bin/bash
# Offline motion-compensated frame rate conversion with svpflow (desktop proof of concept).
#   render.sh <input> <output.mkv> [fps=60000/1001] [quality=high] [extra input options, e.g. "-t 20"]
# Video: decoded and interpolated by the svpflow build, streamed as raw frames with timestamps (NUT) into the system
# ffmpeg, which encodes with NVENC HEVC. Audio, subtitles, chapters and metadata are copied from the input unchanged.
set -o pipefail
. "$(dirname "$0")/../../native/build/env.sh"
IN=${1:?input}; OUT=${2:?output}; FPS=${3:-60000/1001}; Q=${4:-high}; EXTRA=${5:-}
RF="$WORK/render-ffmpeg/bin/ffmpeg"
[ -x "$RF" ] || { echo "build it first: tools/svpflow-render/build-render-ffmpeg.sh" >&2; exit 1; }
NVIDIA_ICD=/usr/share/vulkan/icd.d/nvidia_icd.json      # run the filter on the discrete GPU when there is one
[ -f "$NVIDIA_ICD" ] && export VK_ICD_FILENAMES="$NVIDIA_ICD"
export VK_LOADER_LAYERS_DISABLE='~implicit~'
# shellcheck disable=SC2086
"$RF" -nostdin -v warning -nostats $EXTRA -i "$IN" -map 0:v:0 \
      -vf "format=nv12,svpflow=fps=$FPS:quality=$Q" -fps_mode passthrough -c:v rawvideo -f nut - |
ffmpeg -nostdin -v warning -stats -y -f nut -i - $EXTRA -i "$IN" \
       -map 0:v -map 1:a? -map 1:s? -map_metadata 1 -map_chapters 1 \
       -c:v hevc_nvenc -preset p6 -tune hq -rc vbr -cq 32 -b:v 0 -profile:v main -spatial-aq 1 -temporal-aq 1 -rc-lookahead 32 \
       -c:a copy -c:s copy -metadata:s:v:0 title="svpflow $FPS fps ($Q)" "$OUT"
