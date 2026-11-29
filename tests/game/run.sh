#!/usr/bin/env bash
# In-flight regression: headless runs from the roster through a scripted flight to the debrief,
# checking how each flight ended (the "game: mission over" line) and the last front-end frame.
#   tests/game/run.sh            prints "name result" per case; exit 1 on a failure
# Cases: takeoff + Ctrl-Q in the air, dive into the ground (killed -> funeral -> roster), a hop
# that lands on the runway again (the runway hooks of src/collide.c), shift-C on the runway
# (seat + chute, ditched), the in-flight menu's END MISSION, F3 (map) from the cockpit (used to
# re-queue itself forever: the run is killed after 60 s).
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"   # tools/frontend_regress.sh p-series: RECON 1991 at night
K9="Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter"
fail=0

run() { # name expect-regex flight-lines [extra keys]
    local name="$1" want="$2" flight="$3" keys="$K9${4:+,$4}"
    printf '%b' "$flight" > "$OUT/$name.txt"
    rm -f "$OUT/t.cfg"
    local log
    log=$(timeout -s KILL 60 "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
        --keys "$keys" --flight "$OUT/$name.txt" --shot "$OUT/$name.ppm" 2>&1 | grep "mission over")
    if [[ "$log" =~ $want ]]; then echo "$name ok"; else echo "$name FAIL: $log"; fail=1; fi
}

run takeoff_ctrlq "status 6, dead 0, ejected 0" \
    "0 key 5\n430 stick 0 70\n470 stick 0 0\n650 key g\n800 key CtrlQ\n"
run crash "status 2, dead 2, ejected 0" \
    "0 key 5\n430 stick 0 70\n470 stick 0 0\n700 stick 0 -110\n2000 end\n" "Enter"
run hop_landing "status 1, dead 0, ejected 0" \
    "0 key 5\n430 stick 0 50\n460 stick 0 0\n470 key 1\n470 stick 0 -60\n500 stick 0 0\n700 stick 0 -30\n710 stick 0 0\n1000 key b\n1600 key CtrlQ\n"
run eject_runway "clock 1[0-9]s: status 1, dead 0, ejected 1" "400 key C\n5000 end\n"
run menu_end "frame [0-9]{2}, clock 1s: status 1, dead 0, ejected 0" "10 key Esc\n11 key Enter\n1000 end\n"
run f3_map_cockpit "frame 300, .*status 1, dead 0, ejected 0" "0 key 5\n100 key F3\n300 key CtrlQ\n"
exit $fail
