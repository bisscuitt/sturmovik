#!/usr/bin/env bash
# Headless end-to-end run: roster -> Pravda -> mission select -> briefing -> map -> loadout ->
# flight (scripted: take off, gear up, chase view, Ctrl-Q) -> debrief -> mission select.
#   tests/game/full_run.sh [OUTDIR]     frames: OUTDIR/*.png (default: a temp dir, printed)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="${1:-$(mktemp -d)}"
mkdir -p "$OUT"
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"   # see tools/frontend_regress.sh (RECON 1991, location 15)
cat > "$OUT/flight.txt" <<EOF
0 shot $OUT/f0000_parked.ppm
0 key 5
300 shot $OUT/f0300_rolling.ppm
430 stick 0 70
470 stick 0 0
600 shot $OUT/f0600_climb.ppm
650 key g
700 key F5
720 shot $OUT/f0720_chase.ppm
730 key F1
731 key BS
740 shot $OUT/f0740_nopanel.ppm
800 key CtrlQ
EOF
rm -f "$OUT/t.cfg"
# front end: 8 x Enter to the loadout, Enter = fly; debrief: Enter (guard picture), Enter x3 pages
"$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
    --keys "Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter" \
    --flight "$OUT/flight.txt" --shot "$OUT/zz_end.ppm"
for f in "$OUT"/*.ppm; do convert "$f" "${f%.ppm}.png" && rm "$f"; done
echo "frames in $OUT"
