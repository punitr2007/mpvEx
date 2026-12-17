#!/bin/bash
# Host tests for the svpflow filter. Usage: filter_test.sh [path-to-ffmpeg]
. "$(dirname "$0")/../../build/env.sh"
FF=${1:-$WORK/host-ffmpeg/bin/ffmpeg}
export ASAN_OPTIONS=detect_leaks=1
export VK_LOADER_LAYERS_DISABLE='~implicit~'   # frame-generation layers on dev machines are not under test
fails=0
ok()  { echo "PASS: $1"; }
bad() { echo "FAIL: $1"; fails=$((fails+1)); }
src() { echo "testsrc2=size=160x120:rate=$1:duration=$2"; }
crc() { "$FF" -v error -f lavfi -i "$1" -vf "$2" -fps_mode passthrough -f framecrc - 2>&1 | grep -E '^ *[0-9]+, '; }
pts() { crc "$1" "$2" | awk -F', *' '{print $3}'; }
# timestamps straight from the filter graph (the CLI muxer hides non-monotonic output)
gpts() { "$FF" -v info -f lavfi -i "$1" -vf "$2,showinfo" -f null - 2>&1 | sed -n 's/.*Parsed_showinfo.* n: *[0-9]* pts: *\([0-9-]*\) .*/\1/p'; }

# 1. 24000/1001 -> 60000/1001: pts strictly +1, count about 10 s * 59.94
P=$(pts "$(src 24000/1001 10)" "svpflow=fps=60000/1001")
n=$(echo "$P" | wc -l)
steps=$(echo "$P" | awk 'NR>1 && $1-p!=1 {b++} {p=$1} END{print b+0}')
{ [ "$steps" = 0 ] && [ "$n" -ge 595 ] && [ "$n" -le 605 ]; } && ok "cadence: $n frames, pts step 1" || bad "cadence: n=$n non-unit steps=$steps"

# 2. discontinuity (timeline jumps back 3 s at frame 120): grid restarts at the new time
P=$(gpts "$(src 24000/1001 10)" "setpts='if(gte(N,120),PTS-3/TB,PTS)',svpflow=fps=60")
back=$(echo "$P" | awk 'NR>1 && $1<p {c++; at=NR; v=$1} {p=$1} END{print c+0, at, v}')
set -- $back
after=$(echo "$P" | awk -v s="$2" 'NR>s && $1-p!=1 {b++} NR>=s {p=$1} END{print b+0}')
{ [ "$1" = 1 ] && [ "$3" = 120 ] && [ "$after" = 0 ]; } && ok "reset: restarts at pts 120, then +1" || bad "reset: backward steps=$1 first_after=$3 broken_after=$after"

# 3. pass-through: source rate at or above the target, equal rate, single frame
for case in "24:svpflow=fps=12" "24000/1001:svpflow=fps=24000/1001" "60:svpflow=fps=60" "24:svpflow=fps=60,frames_only1"; do
  r=${case%%:*}; f=${case#*:}
  if [ "$f" = "svpflow=fps=60,frames_only1" ]; then
    A=$(crc "$(src 24 0.04)" "format=nv12,svpflow=fps=60"); B=$(crc "$(src 24 0.04)" "format=nv12,null")   # 0.04 s at 24 fps is exactly one frame
    [ "$(echo "$B" | wc -l)" = 1 ] || bad "single frame setup: source has $(echo "$B" | wc -l) frames"
    name="single frame unchanged"
  else
    A=$(crc "$(src $r 2)" "format=nv12,$f"); B=$(crc "$(src $r 2)" "format=nv12,null"); name="pass-through $f on $r"
  fi
  [ -n "$A" ] && [ "$A" = "$B" ] && ok "$name" || bad "$name"
done

# 4. flush: the last source frame is held for its interval
P=$(pts "$(src 24000/1001 0.417)" "svpflow=fps=60")   # 10 source frames (0.417 s at 23.976 fps)
last=$(echo "$P" | tail -1)
{ [ "$last" -ge 23 ] && [ "$last" -le 25 ]; } && ok "flush: last pts $last" || bad "flush: last pts $last (want 23..25)"

# 5. sanitizers: errors in svpflow code fail; driver-internal leak reports (unattributable) are ignored
E=$("$FF" -v error -f lavfi -i "$(src 24000/1001 3)" -vf format=nv12,svpflow=fps=60000/1001 -f null - 2>&1 >/dev/null)
if echo "$E" | grep -qE "ERROR: AddressSanitizer|runtime error|svpflow_gpu\.c|vf_svpflow\.c|svpflow_timing\.c"; then bad "sanitizer: $(echo "$E" | head -5)"; else ok "no ASan/UBSan errors or leaks in svpflow code"; fi

# 6. the GPU path really synthesizes: moving content differs from the nearest-frame stub
A=$(crc "$(src 24000/1001 2)" "format=nv12,svpflow=fps=60000/1001" | awk -F', *' '{print $6}' | sort -u | wc -l)
[ "$A" -gt 60 ] && ok "synthesized frames differ from source frames ($A distinct frames)" || bad "only $A distinct frames: no synthesis?"

# 7. no Vulkan driver: warn once and pass frames through unchanged, never fail the stream
A=$(VK_ICD_FILENAMES=/nonexistent crc "$(src 24 1)" "format=nv12,svpflow=fps=60"); B=$(crc "$(src 24 1)" "format=nv12,null")
W=$(VK_ICD_FILENAMES=/nonexistent "$FF" -v warning -f lavfi -i "$(src 24 1)" -vf format=nv12,svpflow=fps=60 -f null - 2>&1 | grep -c "GPU engine unavailable")
{ [ -n "$A" ] && [ "$A" = "$B" ] && [ "$W" = 1 ]; } && ok "no Vulkan: warned once, frames passed through" || bad "no Vulkan: warnings=$W, identical=$([ "$A" = "$B" ] && echo yes || echo no)"

[ $fails -eq 0 ] && echo "ALL PASS" || echo "$fails FAILED"
exit $fails
