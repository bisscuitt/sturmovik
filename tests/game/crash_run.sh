#!/usr/bin/env bash
# Headless end-to-end crash: take off, push the nose down into the ground -> fate 4 (killed) ->
# funeral picture -> roster (the dead pilot's slot cleared), like build/shots/end c04/c05.
#   tests/game/crash_run.sh [OUTDIR]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="${1:-$(mktemp -d)}"
mkdir -p "$OUT"
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"
cat > "$OUT/flight.txt" <<EOF
0 key 5
430 stick 0 70
470 stick 0 0
700 stick 0 -110
760 shot $OUT/f0760_diving.ppm
2000 end
EOF
rm -f "$OUT/t.cfg"
# debrief: the funeral picture waits for a key; the roster after it is the last frame
"$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
    --keys "Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter" \
    --flight "$OUT/flight.txt" --shot "$OUT/zz_end.ppm"
for f in "$OUT"/*.ppm; do convert "$f" "${f%.ppm}.png" && rm "$f"; done
echo "frames in $OUT"
