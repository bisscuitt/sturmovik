#!/usr/bin/env bash
# Headless + silent DOSBox harness for reference captures of the original game.
#   tools/dosbox-headless.sh start [exe-args]   boot SU25.EXE on a private Xvfb display
#   tools/dosbox-headless.sh key <xdotool keys...>  e.g. key Return  /  key --delay 200 1 2 Return
#   tools/dosbox-headless.sh type "text"
#   tools/dosbox-headless.sh shot <out.png>     screenshot of the DOSBox window
#   tools/dosbox-headless.sh stop
# Env: SU25_EXE=path  boot a different (e.g. unpacked+patched) exe; SU25_CYCLES; SU25_DISPLAY;
#      SU25_ROOT  repo with su25/ data (default this repo)
#      SU25_RUNDIR  private state dir (default $ROOT/build/dosbox) so parallel users don't clash
#      SU25_CFG=path  put this su25.cfg next to the game before booting
# Never touches the real display or audio: DISPLAY is a private Xvfb, SDL audio is the
# dummy driver and every emulated sound device is disabled.
set -euo pipefail
ROOT="${SU25_ROOT:-$(cd "$(dirname "$0")/.." && pwd)}"
RUN="${SU25_RUNDIR:-$ROOT/build/dosbox}"
DISP="${SU25_DISPLAY:-:97}"
C="$RUN/c"
mkdir -p "$RUN"

export DISPLAY="$DISP"
export SDL_AUDIODRIVER=dummy

cmd="${1:-}"; shift || true
case "$cmd" in
start)
  "$0" stop >/dev/null 2>&1 || true
  rm -rf "$C"; mkdir -p "$C/SU25"; cp "$ROOT"/su25/* "$C/SU25/"; [ -n "${SU25_EXE:-}" ] && cp "$SU25_EXE" "$C/SU25/SU25.EXE"
  [ -n "${SU25_CFG:-}" ] && cp "$SU25_CFG" "$C/SU25/su25.cfg"
  cat > "$RUN/dosbox.conf" <<EOF
[sdl]
fullscreen=false
output=surface
usescancodes=false
[dosbox]
machine=svga_s3
memsize=4
captures=$RUN/capture
[render]
frameskip=0
aspect=false
scaler=none
[cpu]
core=auto
cputype=auto
cycles=${SU25_CYCLES:-12000}
[mixer]
nosound=true
[midi]
mpu401=none
mididevice=none
[sblaster]
sbtype=none
oplmode=none
[gus]
gus=false
[speaker]
pcspeaker=false
tandy=off
disney=false
[joystick]
joysticktype=none
[serial]
serial1=disabled
serial2=disabled
[dos]
xms=true
ems=true
umb=true
[autoexec]
mount c "$C"
c:
cd \\SU25
SU25.EXE $*
EOF
  Xvfb "$DISP" -screen 0 800x600x24 -nolisten tcp >"$RUN/xvfb.log" 2>&1 &
  echo $! > "$RUN/xvfb.pid"
  sleep 1
  dosbox -conf "$RUN/dosbox.conf" -noconsole >"$RUN/dosbox.log" 2>&1 &
  echo $! > "$RUN/dosbox.pid"
  sleep 2
  echo "started on $DISP (dosbox pid $(cat "$RUN/dosbox.pid"))"
  ;;
win)
  xdotool search --class dosbox 2>/dev/null | head -1 || xdotool search --name DOSBox | head -1
  ;;
key)
  W="$("$0" win)"; xdotool windowfocus --sync "$W" 2>/dev/null || true
  xdotool key --delay "${SU25_KEYDELAY:-120}" "$@"
  ;;
type)
  W="$("$0" win)"; xdotool windowfocus --sync "$W" 2>/dev/null || true
  xdotool type --delay 120 "$1"
  ;;
shot)
  out="${1:?out.png}"; W="$("$0" win)"
  xwd -silent -id "$W" | convert xwd:- -crop 640x400+0+0 +repage "$out" 2>/dev/null || \
    xwd -silent -id "$W" | convert xwd:- "$out"
  echo "$out"
  ;;
stop)
  for p in dosbox xvfb; do
    [ -f "$RUN/$p.pid" ] && kill "$(cat "$RUN/$p.pid")" 2>/dev/null || true
    rm -f "$RUN/$p.pid"
  done
  ;;
*) sed -n '2,8p' "$0"; exit 1 ;;
esac
