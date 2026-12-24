#!/system/bin/sh
# Chunked RIFE frame interpolation on an Android phone (adb shell or Termux), with a progress
# notification, a status file and resume.
#
#   sh rife-phone.sh <input> <output.mkv> [out_fps=48] [model=rife-v4.6]
#   env: CHUNK=120 (source frames per chunk)  BR=8M  SRC_FPS=24000/1001 (override detection)
#        UHD=1 (flow at half resolution)  JOBS=1:1:1 (less memory)  KEEP_PARTS=1
# Needs a GPU with fp16 storage (Adreno 7xx: yes, Adreno 5xx: no); see RIFE-ON-PHONE.md.
#
# Layout next to this script: rffmpeg (build-android-ffmpeg.sh), rife/rife-ncnn-vulkan, rife/models/<model>.
# Each chunk takes CHUNK+1 source frames (one overlap frame) and RIFE_SCALE = src/out fps, so frames
# between chunks are interpolated too. Temporary PNGs exist for one chunk at a time only.
# Start detached:  nohup sh rife-phone.sh in.mp4 out.mkv > rife.log 2>&1 &
IN="$1"; OUT="$2"; OUTFPS="${3:-48}"; MODEL="${4:-rife-v4.6}"
[ -n "$IN" ] && [ -n "$OUT" ] || { echo "usage: rife-phone.sh <input> <output.mkv> [out_fps] [model]"; exit 1; }
N="${CHUNK:-120}"; BR="${BR:-8M}"; UHD="${UHD:-0}"
DIR=$(cd "$(dirname "$0")" && pwd); FF="$DIR/rffmpeg"; RIFE="$DIR/rife/rife-ncnn-vulkan"; MODELS="$DIR/rife/models"
PARTS="$OUT.parts"; STATUS="$OUT.status"; TAG=rife
mkdir -p "$PARTS"

notify() {
    if command -v termux-notification >/dev/null 2>&1; then
        termux-notification --id "$TAG" --ongoing --alert-once -t "$1" -c "$2"
    else
        cmd notification post -S bigtext -t "$1" "$TAG" "$2" >/dev/null 2>&1
    fi
}
calc() { awk "BEGIN{ $1 }"; }
hms() { s=$1; printf '%d:%02d:%02d' $((s / 3600)) $((s % 3600 / 60)) $((s % 60)); }
bar() { n=$(( $1 / 5 )); b=""; i=0; while [ $i -lt 20 ]; do [ $i -lt $n ] && b="$b#" || b="$b-"; i=$((i + 1)); done; echo "[$b]"; }

INFO=$("$FF" -hide_banner -i "$IN" 2>&1)
SRCFPS="${SRC_FPS:-$(echo "$INFO" | grep -m1 'Video:' | grep -o '[0-9.]* fps' | cut -d' ' -f1)}"
DUR=$(echo "$INFO" | grep -o 'Duration: [0-9:.]*' | head -1 | cut -d' ' -f2 | awk -F: '{ print $1 * 3600 + $2 * 60 + $3 }')
SRCN=$(calc "printf \"%d\", $DUR * ($SRCFPS) + 0.5")
RATIO=$(calc "printf \"%.9f\", ($OUTFPS) / ($SRCFPS)")
SCALE=$(calc "printf \"%.9f\", ($SRCFPS) / ($OUTFPS)")
K=$(( (SRCN - 2) / N + 1 ))
TOTALOUT=$(calc "printf \"%d\", ($SRCN - 1) * $RATIO + 1")
echo "source $SRCN frames at $SRCFPS fps, $DUR s -> $OUTFPS fps, ~$TOTALOUT frames, $K chunks of $N, model $MODEL"
UFLAG=""; [ "$UHD" = 1 ] && UFLAG="-u"

START=$(date +%s); DONE_NOW=0; OUTDONE=0
k=0
while [ $k -lt $K ]; do
    P="$PARTS/$(printf '%05d' $k)"
    if [ -f "$P.done" ]; then OUTDONE=$((OUTDONE + $(cat "$P.done"))); k=$((k + 1)); continue; fi
    rm -rf "$P.in" "$P.out"; mkdir -p "$P.in" "$P.out"
    S=$((k * N))
    T=$(calc "printf \"%.6f\", ($S - 0.25) / ($SRCFPS)"); [ $S -eq 0 ] && T=0
    "$FF" -v error -nostdin -y -ss "$T" -i "$IN" -map 0:v:0 -frames:v $((N + 1)) -fps_mode passthrough \
        -c:v png -compression_level 1 "$P.in/%08d.png" || { notify "RIFE render" "FAILED extracting chunk $k"; exit 1; }
    F=$(ls "$P.in" | wc -l)
    if [ $k -lt $((K - 1)) ]; then M=$(calc "printf \"%d\", $N * $RATIO + 0.5")
    else M=$(calc "printf \"%d\", ($F - 1) * $RATIO + 1"); fi
    RIFE_SCALE=$SCALE "$RIFE" -i "$P.in" -o "$P.out" -n "$M" -m "$MODELS/$MODEL" $UFLAG -j "${JOBS:-1:2:2}" \
        > "$P.rife.log" 2>&1 || { notify "RIFE render" "FAILED in RIFE, chunk $k (see $P.rife.log)"; exit 1; }
    "$FF" -v error -nostdin -y -framerate "$OUTFPS" -i "$P.out/%08d.png" -vf format=nv12 \
        -c:v hevc_mediacodec -pix_fmt nv12 -g 120 -b:v "$BR" "$P.mkv" || { notify "RIFE render" "FAILED encoding chunk $k"; exit 1; }
    rm -rf "$P.in" "$P.out" "$P.rife.log"; echo "$M" > "$P.done"
    OUTDONE=$((OUTDONE + M)); DONE_NOW=$((DONE_NOW + 1)); k=$((k + 1))
    EL=$(( $(date +%s) - START )); ETA=$(( EL * (K - k) / DONE_NOW )); PCT=$(( k * 100 / K ))
    LINE="$(bar $PCT) $PCT%  chunk $k/$K  $OUTDONE/$TOTALOUT frames  elapsed $(hms $EL)  ETA $(hms $ETA)"
    echo "$LINE" | tee "$STATUS"; notify "RIFE render $PCT%" "$(basename "$OUT") ($MODEL)
$LINE"
done

LIST="$PARTS/list.txt"; : > "$LIST"
k=0; while [ $k -lt $K ]; do echo "file '$(printf '%05d' $k).mkv'" >> "$LIST"; k=$((k + 1)); done
"$FF" -v error -nostdin -y -f concat -safe 0 -i "$LIST" -i "$IN" -map 0:v -map 1:a? -c copy "$OUT" \
    || { notify "RIFE render" "FAILED joining chunks"; exit 1; }
[ "$KEEP_PARTS" = 1 ] || rm -rf "$PARTS"
MSG="Done in $(hms $(( $(date +%s) - START ))): $(basename "$OUT")"
echo "$MSG" | tee -a "$STATUS"; notify "RIFE render" "$MSG"
