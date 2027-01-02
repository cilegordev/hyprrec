#!/bin/sh
# End-to-end test in headless Sway with a fake Hyprland IPC.
# Requires: sway grim ffmpeg pulseaudio python3 gcc. Usage: tests/run.sh BUILD_DIR OUT_DIR
set -e
T=$(cd "$(dirname "$0")" && pwd); BUILD=$(cd "$1" && pwd); mkdir -p "$2"; OUT=$(cd "$2" && pwd)
rm -f "$OUT"/*.png "$OUT"/*.mp4
export XDG_RUNTIME_DIR=$(mktemp -d) HYPRLAND_INSTANCE_SIGNATURE=test HOME="$OUT/home" XDG_STATE_HOME="$OUT/state"
chmod 700 "$XDG_RUNTIME_DIR"
R="$BUILD/hyprcapture"
wayland-scanner client-header "$T/wlr-virtual-pointer-unstable-v1.xml" "$OUT/vp-client.h"
wayland-scanner private-code "$T/wlr-virtual-pointer-unstable-v1.xml" "$OUT/vp.c"
gcc -I"$OUT" "$T/vpointer.c" "$OUT/vp.c" -lwayland-client -o "$OUT/vpointer"
pulseaudio -n --exit-idle-time=-1 -L module-null-sink -L module-native-protocol-unix -D
printf 'output HEADLESS-1 resolution 1280x720\noutput * bg #3b4252 solid_color\n' > "$XDG_RUNTIME_DIR/sway.conf"
WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 sway --unsupported-gpu -c "$XDG_RUNTIME_DIR/sway.conf" >"$OUT/sway.log" 2>&1 &
SWAY=$!; sleep 2
export WAYLAND_DISPLAY=$(cd "$XDG_RUNTIME_DIR" && ls | grep -E '^wayland-[0-9]+$' | head -1)
export SWAYSOCK=$(ls "$XDG_RUNTIME_DIR"/sway-ipc.*.sock)
FAKE=
trap 'kill $SWAY $FAKE 2>/dev/null; pulseaudio -k 2>/dev/null || true' EXIT
fake() { [ -z "$FAKE" ] || kill $FAKE; python3 "$T/fake_hyprland.py" "$XDG_RUNTIME_DIR/hypr/test" "$1" & FAKE=$!; sleep 0.5; }
# A persistent virtual pointer gives the seat a pointer.
mkfifo "$OUT/ptr" 2>/dev/null || true
"$OUT/vpointer" < "$OUT/ptr" & exec 3>"$OUT/ptr"
ptr() { printf "$1" >&3; sleep 0.7; }
same() { python3 - "$1" "$2" <<'PY'
import subprocess, sys
raw = [subprocess.check_output(["ffmpeg", "-v", "error", "-i", f, "-f", "rawvideo", "-pix_fmt", "rgb24", "-"]) for f in sys.argv[1:]]
assert raw[0] == raw[1], "images differ: %s %s" % tuple(sys.argv[1:])
print("same", sys.argv[1].rsplit("/", 1)[-1])
PY
}
size() { ffprobe -v error -select_streams v -show_entries stream=width,height -of csv=p=0 "$1"; }

fake 0
ptr 'move 640 360\n'
# Draw something that is not symmetric, so a wrong rotation is visible.
swaymsg 'output * bg #ff0000 solid_color' >/dev/null
"$R" -h >/dev/null
for t in 0:normal 1:90 2:180 3:270 4:flipped 5:flipped-90 6:flipped-180 7:flipped-270; do
    n=${t%:*}; fake $n
    swaymsg "output HEADLESS-1 transform ${t#*:}" >/dev/null
    python3 - "$OUT/bg.png" <<'PY'
import subprocess, sys
subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc=size=1280x720", "-frames:v", "1", sys.argv[1]], check=True)
PY
    swaymsg "output * bg $OUT/bg.png stretch" >/dev/null; sleep 1
    "$R" shot -C -o "$OUT/t$n.png" >/dev/null
    grim "$OUT/grim$n.png"
    same "$OUT/t$n.png" "$OUT/grim$n.png"
done
fake 0; swaymsg 'output HEADLESS-1 transform normal' >/dev/null; sleep 1

"$R" shot -C -g "100,50 300x200" -o "$OUT/geom.png" >/dev/null
grim -g "100,50 300x200" "$OUT/geom_grim.png"; same "$OUT/geom.png" "$OUT/geom_grim.png"

# Active window, and a window picked by clicking
grim -g "200,150 400x300" "$OUT/win_grim.png"
"$R" shot -w -C -o "$OUT/active.png" >/dev/null; same "$OUT/active.png" "$OUT/win_grim.png"
"$R" shot -W -C -o "$OUT/picked.png" >/dev/null & P=$!; sleep 1.5
ptr 'move 300 250\nclick\n'; wait $P; same "$OUT/picked.png" "$OUT/win_grim.png"
"$R" start -w -t 1 -o "$OUT/win.mp4" >/dev/null; [ "$(ffprobe -v error -select_streams v -show_entries stream=width,height -of csv=p=0 "$OUT/win.mp4")" = 400,300 ]; echo "window recording ok"

ptr 'move 640 600\n' # headless Sway keeps a software cursor in captures
# Region selected by dragging on the frozen picture
"$R" shot -r -C -o "$OUT/drag.png" >/dev/null & P=$!; sleep 1.5
ptr 'move 100 50\ndown\nmove 250 150\nmove 400 250\n'; grim "$OUT/overlay.png"; ptr 'up\n'; wait $P
same "$OUT/drag.png" "$OUT/geom_grim.png"

# A click on a window selects its rectangle
"$R" shot -r -C -o "$OUT/click.png" >/dev/null & P=$!; sleep 1.5
ptr 'move 300 250\nclick\n'; wait $P
[ "$(size "$OUT/click.png")" = 400,300 ]; echo "window rectangle ok"

# Recording with audio, pause and resume through the same signals hyprstat sends
ffmpeg -v error -f lavfi -i sine=frequency=440:duration=15 -ac 2 -ar 48000 "$OUT/tone.wav" -y
paplay "$OUT/tone.wav" & TONE=$!
"$R" start -s -i -g "0,0 641x361" -o "$OUT/rec.mp4" >/dev/null & P=$!; sleep 2.5
[ "$("$R" status)" = recording ]; cat "$XDG_RUNTIME_DIR/hyprcapture.state"
"$R" pause; sleep 2; cat "$XDG_RUNTIME_DIR/hyprcapture.state"; "$R" pause; sleep 2
"$R" stop; wait $P
[ "$("$R" status)" = "not recording" ]; [ ! -e "$XDG_RUNTIME_DIR/hyprcapture.state" ]
[ "$(size "$OUT/rec.mp4")" = 640,360 ]
kill $TONE 2>/dev/null || true
ffprobe -v error -show_entries stream=codec_type,codec_name,duration -of csv=p=0 "$OUT/rec.mp4"
python3 - "$OUT/rec.mp4" <<'PY'
import re, subprocess, sys
d = [float(x) for x in subprocess.check_output(["ffprobe", "-v", "error", "-show_entries", "stream=duration", "-of", "csv=p=0", sys.argv[1]]).split()]
assert len(d) == 2 and abs(d[0] - d[1]) < 0.15, "audio and video lengths differ: %s" % d
log = subprocess.run(["ffmpeg", "-i", sys.argv[1], "-af", "volumedetect", "-vn", "-f", "null", "-"], capture_output=True, text=True).stderr
peak = float(re.search(r"max_volume: (-?[\d.]+)", log).group(1))
assert peak > -40, "audio is silent"
print("audio ok, peak", peak)
PY
"$R" start -t 2 -f 60 -o "$OUT/limit.mp4" >/dev/null
ffprobe -v error -show_entries stream=duration,nb_frames -of csv=p=0 "$OUT/limit.mp4"

# The panel: take a screenshot with its main button (340x368, centered on 1280x720)
"$R" >/dev/null & P=$!; sleep 1.5; grim "$OUT/panel.png"
ptr 'move 640 510\nclick\n'; wait $P
ls "$HOME"/Pictures/Screenshot_*.png >/dev/null; echo "panel screenshot ok"
"$R" >/dev/null & P=$!; sleep 1.5
ptr 'move 720 240\nclick\n'; grim "$OUT/panel_record.png"; ptr 'move 640 510\nclick\nsleep 2500\n'; sleep 2.5
"$R" >/dev/null & Q=$!; sleep 1.5; grim "$OUT/panel_recording.png"
ptr 'move 720 386\nclick\n'; wait $Q; wait $P
ls "$HOME"/Videos/Record_*.mp4 >/dev/null; echo "panel recording ok"
echo ALL PASSED
