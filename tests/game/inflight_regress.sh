#!/usr/bin/env bash
# In-flight frame regression: the whole frame of the real game loop against DOSBox captures,
# then the HUD and cockpit regressions (tests/hud/regress.sh, tests/cockpit/regress.sh).
#   tests/game/inflight_regress.sh      exit 1 if anything differs
#   NO_SUBSUITES=1                      only the full-frame check (tests/run_all.sh runs hud/cockpit itself)
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
S="$ROOT/build/shots"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
fail=0
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"   # the p-series session (tools/frontend_regress.sh)
printf '0 shot %s/p9.ppm\n1 end\n' "$OUT" > "$OUT/f.txt"
"$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
    --keys "Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter" --flight "$OUT/f.txt" --shot "$OUT/end.ppm" >/dev/null 2>&1
convert "$OUT/p9.ppm" "$OUT/p9.png"
n=$(compare -fuzz 4% -metric AE "$S/p9.png" "$OUT/p9.png" null: 2>&1 || true)
echo "game_p9_full_frame $n"
[ "$n" = "0" ] || fail=1
if [ -z "${NO_SUBSUITES:-}" ]; then
BIN="$BIN" "$ROOT/tests/hud/regress.sh" | awk '$2 != 0 {bad=1} END {print "hud regression: " (bad ? "FAIL" : "OK"); exit bad}' || fail=1
BIN="$BIN" "$ROOT/tests/cockpit/regress.sh" | tail -1 | grep -q OK && echo "cockpit regression: OK" || { echo "cockpit regression: FAIL"; fail=1; }
fi
exit $fail
