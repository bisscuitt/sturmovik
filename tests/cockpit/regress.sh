#!/usr/bin/env bash
# Cockpit regression (headless): the instrument panel against DOSBox captures of the original.
#
#  1. frames: the port plays the p-series session (tools/frontend_regress.sh picks: RECON 1991)
#     and the a-series session (build/shots/end, jrlt91.cfg) to the cockpit; rows 131..199
#     must match build/shots/p9.png / p10.png / end/a05_flight.png (the 3D view above is the
#     renderer's and is reported only).
#  2. fits: tests/cockpit/fit.c finds the instrument inputs (speed, climb, altitude, heading,
#     pitch/roll, flare/chaff counts) that reproduce each in-flight capture of
#     build/shots/cockpit (README.txt there) and checks the whole panel with them.
# Prints "name panel_px [total_px]" per case; exit 1 if a case is worse than its known value.
#   tests/cockpit/regress.sh [OUTDIR]     BIN=path/to/sturmovik (default build/cmake/sturmovik)
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="${1:-$(mktemp -d)}"
mkdir -p "$OUT"
S="$ROOT/build/shots"; C="$S/cockpit"; E="$S/end"
FIT="$OUT/cockpit-fit"
fail=0

panel_px() { # ref new -> differing pixels in rows 131..199 (4% fuzz, as frontend_regress)
    compare -fuzz 4% -metric AE <(convert "$1" -crop 320x69+0+131 +repage png:-) \
        <(convert "$2" -crop 320x69+0+131 +repage png:-) null: 2>&1 || true
}
all_px() { compare -fuzz 4% -metric AE "$1" "$2" null: 2>&1 || true; }

flight() { # dir cfg picks nenter flightfile
    local d="$1" cfg="$2" picks="$3" n="$4"
    mkdir -p "$d"
    rm -f "$d/t.cfg"; [ -n "$cfg" ] && cp "$cfg" "$d/t.cfg"
    local k; k=$(printf 'Enter,%.0s' $(seq 1 "$n")); k=${k%,}
    "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$d/t.cfg" --picks "$picks" --keys "$k" \
        --flight "$5" --shot "$d/zz_end.ppm" >"$d/log.txt" 2>&1
}

frame_case() { # name ref new known
    local p a; p=$(panel_px "$2" "$3"); a=$(all_px "$2" "$3")
    printf '%-22s %6s   (whole frame %s)\n' "$1" "$p" "$a"
    [ "$p" -le "$4" ] 2>/dev/null || fail=1
}

# ---- 1. frames
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"
cat > "$OUT/p.fly" <<EOF
0 shot $OUT/p/f0000.ppm
20 shot $OUT/p/f0020.ppm
60 shot $OUT/p/f0060.ppm
70 key BS
80 key BS
81 shot $OUT/p/f0081_panel_again.ppm
90 key F5
100 key F1
101 shot $OUT/p/f0101_view_again.ppm
102 key CtrlQ
EOF
flight "$OUT/p" "" "$P" 12 "$OUT/p.fly"
frame_case p9_first_frame  "$S/p9.png"  "$OUT/p/f0000.ppm" 0
frame_case p9_frame20      "$S/p9.png"  "$OUT/p/f0020.ppm" 0
frame_case p10_frame60     "$S/p10.png" "$OUT/p/f0060.ppm" 0
frame_case p9_panel_toggle "$S/p9.png"  "$OUT/p/f0081_panel_again.ppm" 0
frame_case p9_view_toggle  "$S/p9.png"  "$OUT/p/f0101_view_again.ppm" 0
cat > "$OUT/a.fly" <<EOF
420 shot $OUT/a/f0420.ppm
421 key CtrlQ
EOF
flight "$OUT/a" "$E/jrlt91.cfg" "$Z,0,0,0,2,9" 8 "$OUT/a.fly"
frame_case a05_parked_10s  "$E/a05_flight.png" "$OUT/a/f0420.ppm" 0

# ---- 2. fits
"$ROOT/tests/cockpit/build_fit.sh" "$FIT" || { echo "cannot build $FIT"; exit 1; }
HP="hp=0,6,8,4,4,3,3,3,3,0,1" # RECON 1991 Jr. Lt default loadout (jrlt91.cfg)
fit_case() { # name ref known args...
    local name="$1" ref="$2" known="$3"; shift 3
    convert "$ref" -strip "$OUT/$name.ppm"
    local r; r=$("$FIT" "$ROOT/su25" "$OUT/$name.ppm" "$HP" "$@" out="$OUT/$name.fit.ppm")
    local inst; inst=$(echo "$r" | grep -v '^panel\|^  bbox' | awk -F': ' '{s += $NF + 0} END {print s + 0}')
    local p; p=$(echo "$r" | sed -n 's/^panel.*: \([0-9-]*\) px/\1/p')
    printf '%-22s %6s   (instruments %s px)\n' "$name" "$p" "$inst"
    [ "$inst" -le "$known" ] && [ "$p" -le "$known" ] || fail=1
}
fit_case g05_climbing      "$E/g05_climbing.png" 0
fit_case f05_crashing      "$E/f05_crashing.png" 0
fit_case c01_parked        "$C/c01_parked.png" 0
fit_case c02_switches      "$C/c02_switches.png" 0 brake=1 abrake=1 jam=1,1 wp=2 prewp=1
fit_case c03_flares        "$C/c03_flares.png" 0 brake=1 abrake=1 jam=1,1 wp=2 prewp=1 flares=-1 chaff=-1
fit_case d01_rolling       "$C/d01_rolling.png" 0
fit_case d02_climb         "$C/d02_climb.png" 0
for n in d03_gearup d04_bank d05_bank2 d10_descend d11_level; do fit_case "$n" "$C/$n.png" 0 gear=0; done
# d06..d09: the lower-left threat lamp (282,160) is lit in the original: radar illumination of
# threat class 2 (DS:e64e), set by the AI (not ported)
for n in d06_turn d07_level d09_throttle; do fit_case "$n" "$C/$n.png" 18 gear=0; done
fit_case d08_airbrake      "$C/d08_airbrake.png" 18 gear=0 abrake=1
fit_case e01_airborne      "$C/e01_airborne.png" 0
for n in e02_gearup e03_bank_right e04_turn_right e05_bank_left e06_turn_left e07_nose_down e08_recover; do
    fit_case "$n" "$C/$n.png" 0 gear=0
done
# e09: the capture tore at row 187 (the compass tick row below is a frame older): 6 px
fit_case e09_airbrake_flares "$C/e09_airbrake_flares.png" 6 gear=0 abrake=1 flares=-1 chaff=-1
[ $fail = 0 ] && echo "cockpit regression: OK" || echo "cockpit regression: FAILED"
exit $fail
