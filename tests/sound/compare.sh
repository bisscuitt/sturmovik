#!/bin/sh
# Compare the port-write streams of src/sound.c (driver on src/x86.c) with the same driver
# under unicorn (drvtrace.py), for the song and every sfx id, AdLib and PC speaker.
# usage: tests/sound/compare.sh [OUTDIR]   (needs build/assets extracted and the unicorn venv)
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
MAIN=${SU25_MAIN:-$ROOT}
A=${SU25_ASSETS:-$MAIN/build/assets}
DATA=${SU25_DATA:-$MAIN/su25}
BIN=${SU25_BIN:-${BIN:-$ROOT/build/cmake/sturmovik}}
. "$ROOT/tests/pyenv.sh"
OUT=${1:-$(mktemp -d)}
mkdir -p "$OUT"
fail=0
run() { # name device drv song|sfx arg
    name=$1 dev=$2 drv=$3 kind=$4 arg=$5
    if [ "$kind" = song ]; then
        "$PY" -I "$ROOT/tests/sound/drvtrace.py" --drv "$A/$drv" --song "$A/$arg" --ticks 153600 >"$OUT/$name.ref"
        "$BIN" --data "$DATA" --device "$dev" --play-song --wav "$OUT/$name.wav" --log "$OUT/$name.log" 2>/dev/null
    else
        "$PY" -I "$ROOT/tests/sound/drvtrace.py" --drv "$A/$drv" --sfx "$arg" --ticks 5120 >"$OUT/$name.ref"
        "$BIN" --data "$DATA" --device "$dev" --sfx "$arg" --wav "$OUT/$name.wav" --log "$OUT/$name.log" 2>/dev/null
    fi
    if cmp -s "$OUT/$name.ref" "$OUT/$name.log"; then
        echo "ok   $name ($(wc -l <"$OUT/$name.log") writes)"
    else
        echo "DIFF $name"
        fail=1
    fi
}
run adl_song adlib ADLDRIVE.DRV song ADLRUSSI.SNG
run pc_song pc IBMDRIVE.DRV song IBMRUSSI.SNG
for id in 0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25; do
    args=$id
    [ $id = 7 ] || [ $id = 21 ] && args="$id,3"
    [ $id = 19 ] || [ $id = 20 ] && args="$id,150,200"
    run "adl_sfx$id" adlib ADLDRIVE.DRV sfx "$args"
    run "pc_sfx$id" pc IBMDRIVE.DRV sfx "$args"
done
exit $fail
