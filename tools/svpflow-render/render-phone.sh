#!/system/bin/sh
# Offline svpflow render on an Android phone, with a progress notification and a status file.
# Runs on the phone (adb shell or Termux), next to the arm64 ffmpeg from build-android-ffmpeg.sh.
#
#   sh render-phone.sh <input> <output.mkv> [fps=60] [quality=medium] [bitrate=8M]
#
# Start it detached so a dropped adb connection does not kill it:
#   nohup sh render-phone.sh in.mp4 out.mkv > render.log 2>&1 &
# Progress: the notification "svpflow render", or  cat <output>.status
IN="$1"; OUT="$2"; FPS="${3:-60}"; Q="${4:-medium}"; BR="${5:-8M}"
[ -n "$IN" ] && [ -n "$OUT" ] || { echo "usage: render-phone.sh <input> <output.mkv> [fps] [quality] [bitrate]"; exit 1; }
DIR=$(cd "$(dirname "$0")" && pwd); FF="${FF:-$DIR/rffmpeg}"
STATUS="$OUT.status"; TAG=svpflow; INTERVAL=10

notify() {  # title, text
    if command -v termux-notification >/dev/null 2>&1; then
        termux-notification --id "$TAG" --ongoing --alert-once -t "$1" -c "$2"
    else
        cmd notification post -S bigtext -t "$1" "$TAG" "$2" >/dev/null 2>&1
    fi
}

# Expected output frames = input duration x output rate (fps may be a fraction such as 60000/1001).
D=$("$FF" -hide_banner -i "$IN" 2>&1 | grep -o 'Duration: [0-9:.]*' | head -1 | cut -d' ' -f2)
H=${D%%:*}; R=${D#*:}; M=${R%%:*}; S=${R#*:}; SI=${S%.*}; SF=${S#*.}
DUR_MS=$(( (10#$H * 3600 + 10#$M * 60 + 10#$SI) * 1000 + 10#$SF * 10 ))
case "$FPS" in */*) NUM=${FPS%/*}; DEN=${FPS#*/};; *) NUM=$FPS; DEN=1;; esac
TOTAL=$(( DUR_MS * NUM / DEN / 1000 )); [ "$TOTAL" -gt 0 ] || TOTAL=1

bar() {  # percent -> 20-character bar
    n=$(( $1 / 5 )); b=""; i=0
    while [ $i -lt 20 ]; do [ $i -lt $n ] && b="$b#" || b="$b-"; i=$((i + 1)); done
    echo "[$b]"
}
hms() { s=$1; printf '%d:%02d:%02d' $((s / 3600)) $((s % 3600 / 60)) $((s % 60)); }

START=$(date +%s); LAST=0; FRAME=0
notify "svpflow render" "Starting: $(basename "$IN") -> $FPS fps ($Q)"
"$FF" -hide_banner -nostdin -v warning -nostats -progress pipe:1 -y -i "$IN" -map 0:v:0 -map 0:a? \
    -vf "format=nv12,svpflow=fps=$FPS:quality=$Q" -c:v hevc_mediacodec -pix_fmt nv12 -g 120 -b:v "$BR" -c:a copy "$OUT" \
    2> "$OUT.err" | while IFS='=' read -r k v; do
    case "$k" in
        frame) FRAME=$v ;;
        progress)
            NOW=$(date +%s); EL=$((NOW - START))
            if [ $((NOW - LAST)) -ge $INTERVAL ] || [ "$v" = end ]; then
                LAST=$NOW; P=$((FRAME * 100 / TOTAL)); [ $P -gt 100 ] && P=100
                if [ "$FRAME" -gt 0 ] && [ $EL -gt 0 ]; then
                    FPS10=$((FRAME * 10 / EL)); ETA=$(( (TOTAL - FRAME) * EL / FRAME )); [ $ETA -lt 0 ] && ETA=0
                else FPS10=0; ETA=0; fi
                LINE="$(bar $P) $P%  $FRAME/$TOTAL frames  $((FPS10 / 10)).$((FPS10 % 10)) fps  elapsed $(hms $EL)  ETA $(hms $ETA)"
                echo "$LINE" > "$STATUS"; echo "$LINE"
                notify "svpflow render $P%" "$(basename "$OUT")
$LINE"
            fi ;;
    esac
done
RC=$(tail -c 2000 "$OUT.err" | grep -ciE 'error|failed')
EL=$(( $(date +%s) - START ))
if [ "$RC" -eq 0 ] && [ -s "$OUT" ]; then
    MSG="Done in $(hms $EL): $(basename "$OUT")"
else
    MSG="FAILED after $(hms $EL), see $OUT.err"
fi
echo "$MSG" | tee -a "$STATUS"; notify "svpflow render" "$MSG"
