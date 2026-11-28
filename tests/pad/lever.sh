#!/usr/bin/env bash
# Absolute throttle ([gamepad]/[joystick] throttle = absolute): the scripted "FRAME lever PCT"
# goes through the same code as a real axis (game.c throttle_absolute). A flight driven by lever
# moves must equal, trace line for trace line, the flight with the 6 / ` key presses that the
# lever stands for, and the throttle must sit on the expected 5 % marks (with hysteresis).
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"   # tools/frontend_regress.sh p-series: RECON 1991 at night
K9="Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter"
keys() { for ((i = 0; i < $3; i++)); do echo "$1 key $2"; done; }

# lever: 100, 40, 73 (-> 75), 77 and 78 (inside the hysteresis: stays 75), 79 (-> 80), 0
printf '0 lever 100\n100 lever 40\n200 lever 73\n300 lever 77\n310 lever 78\n320 lever 79\n400 lever 0\n450 end\n' > "$OUT/lever.txt"
{ keys 0 6 20; keys 100 '`' 12; keys 200 6 7; keys 320 6 1; keys 400 '`' 16; echo "450 end"; } > "$OUT/keys.txt"

fly() {
    rm -f "$OUT/t.cfg"
    SU_GAME_TRACE=1 "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
        --keys "$K9" --flight "$1" --shot "$OUT/end.ppm" 2>&1 | grep -E "^trace:|mission over"
}
fly "$OUT/lever.txt" > "$OUT/lever.log"
fly "$OUT/keys.txt" > "$OUT/keys.log"
fail=0
thr() { grep "^trace: f $1 " "$OUT/lever.log" | sed 's/.* thr \([0-9-]*\).*/\1/'; }
for want in "75 100" "175 40" "275 75" "300 75" "350 80" "425 0"; do
    set -- $want
    got=$(thr "$1")
    if [ "$got" = "$2" ]; then echo "ok   lever: frame $1 throttle $2 %"; else echo "FAIL: lever: frame $1 throttle $got, want $2"; fail=1; fi
done
n=$(wc -l < "$OUT/lever.log")
if [ "$n" -gt 10 ] && cmp -s "$OUT/lever.log" "$OUT/keys.log"; then
    echo "ok   lever flight = key flight ($n trace lines)"
else
    echo "FAIL: lever flight differs from the key flight"; diff "$OUT/lever.log" "$OUT/keys.log" | head -5; fail=1
fi
exit $fail
