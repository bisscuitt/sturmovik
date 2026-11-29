#!/usr/bin/env bash
# Modern display (src/render_hd.c, src/modern.c): headless runs with the opt-in flags.
#   tests/modern/run.sh        prints "name ok|FAIL ..." per check; exit 1 on a failure
# Checks:
#   default      no flags and --classic give the same 320x200 frames (the original path; the other
#                suites check those frames against the original pixel for pixel)
#   size         --res 3 --aspect 16:9 shots are 1278x600; --res 2 (4:3) 640x400
#   panel        in a modern cockpit frame the instrument panel (2D layer) is the 1x frame scaled
#                up exactly, centred on the wide canvas; the 3D view has new detail (not a plain
#                upscale of the 1x picture)
#   sim          the simulation is untouched: the same flights (take-off with explosions of 30
#                missile hits, the ARTIL cannon strike) log the same positions, hits, damage, kills
#                and score with and without the modern flags (the explosions' random debris is
#                replayed, not redrawn from the game's RNG)
#   far          --view-dist 4 draws more objects than 1x from the same viewpoint
#   interp       --interp-alpha 0 / 0.5 / 1 give three different pictures of a moving scene
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/tests/pyenv.sh"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
D="$ROOT/su25"
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P_DAY="0,0,1,20,0,2,6,1,$Z,0,0,0,15"  # RECON 1991, day (tests/render)
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"      # p-series: RECON 1991 at night
K9="Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter"
fail=0
ok() { echo "$1 ok"; }
bad() { echo "$1 FAIL: $2"; fail=1; }

fly() { # dir picks keys flight [flags...]: run, shots into dir, log to dir/log
    local dir="$1" picks="$2" keys="$3" flight="$4"; shift 4
    mkdir -p "$dir"; rm -f "$dir/t.cfg"
    sed "s#@#$dir/#" "$flight" > "$dir/flight.txt"
    SU_WPN_TRACE=1 "$BIN" --data "$D" --screen frontend --headless --cfg "$dir/t.cfg" --picks "$picks" \
        --keys "$keys" --flight "$dir/flight.txt" --shot "$dir/end.ppm" "$@" > "$dir/log" 2>&1
}
size() { head -c 20 "$1" | sed -n 2p; }

# a take-off in the cockpit, then the chase view
cat > "$OUT/takeoff.txt" <<'EOF'
0 key 5
300 shot @roll300.ppm
430 stick 0 70
460 stick 0 0
540 shot @climb540.ppm
650 key g
700 shot @cockpit700.ppm
701 key F5
704 shot @chase704.ppm
705 end
EOF
fly "$OUT/a" "$P_DAY" "$K9" "$OUT/takeoff.txt"
fly "$OUT/b" "$P_DAY" "$K9" "$OUT/takeoff.txt" --classic
d=0
for f in roll300 climb540 cockpit700 chase704; do cmp -s "$OUT/a/$f.ppm" "$OUT/b/$f.ppm" || d=1; done
[ $d = 0 ] && [ "$(size "$OUT/a/climb540.ppm")" = "320 200" ] && ok default || bad default "--classic differs"

fly "$OUT/m" "$P_DAY" "$K9" "$OUT/takeoff.txt" --res 3 --aspect 16:9 --view-dist 2
fly "$OUT/r2" "$P_DAY" "$K9" "$OUT/takeoff.txt" --res 2
if [ "$(size "$OUT/m/cockpit700.ppm")" = "1278 600" ] && [ "$(size "$OUT/r2/cockpit700.ppm")" = "640 400" ]; then ok size
else bad size "$(size "$OUT/m/cockpit700.ppm") / $(size "$OUT/r2/cockpit700.ppm")"; fi

r=$("$PY" - "$OUT/a/cockpit700.ppm" "$OUT/m/cockpit700.ppm" <<'EOF'
import sys
def ppm(p):
    d = open(p, 'rb').read().split(b'\n', 3)
    w, h = map(int, d[1].split()); return w, h, d[3]
w1, h1, a = ppm(sys.argv[1]); W, H, b = ppm(sys.argv[2])
s = H // h1; ox = (W // s - w1) // 2
px = lambda buf, w, x, y: buf[3 * (y * w + x):3 * (y * w + x) + 3]
# rows 131.. are the panel: every hi-res pixel of the block is the 1x pixel
bad = sum(1 for y in range(131 * s, H) for x in range(0, w1 * s, 2)
          if px(b, W, ox * s + x, y) != px(a, w1, x // s, y // s))
# the 3D view: hi-res pixels inside a block that differ from their block's corner
fine = sum(1 for y in range(0, 131 * s) for x in range(W) if y % s and x % s and px(b, W, x, y) != px(b, W, x - x % s, y - y % s))
print(bad, fine)
EOF
)
set -- $r
[ "${1:-1}" = 0 ] && [ "${2:-0}" -gt 200 ] && ok panel || bad panel "panel mismatches ${1:-?}, fine 3D pixels ${2:-?}"

# the simulation with and without the modern display
sim() { grep -E "^(wpn|game|debrief):" "$1/log" | sed "s#$1/##"; }
awk 'BEGIN { for (i = 0; i < 30; i++) printf "%d launch 24 1302\n", 20 + 40 * i; print "600 shot @hit600.ppm"; print "1300 key CtrlQ" }' > "$OUT/hits.txt"
fly "$OUT/h0" "$P" "$K9" "$OUT/hits.txt"
fly "$OUT/h1" "$P" "$K9" "$OUT/hits.txt" --res 4 --aspect 21:9 --view-dist 4
KS="Enter,Enter,Enter,Enter,Down,Down,Down,Enter,Enter,Enter,Enter,Enter,Enter"
awk 'BEGIN {
    n = split("101450,60725 101706,60981 101194,60981 101002,60341 101898,60341", s, " "); f = 2
    for (i = 1; i <= n; i++) {
        split(s[i], p, ","); printf "%d place %d %d 0\n", f, p[1] - 238933, p[2] - 100 - 33048; f += 3
        for (k = 0; k < 25; k++) { printf "%d key Space\n", f; f += 3 }
    }
    printf "%d key CtrlQ\n", f + 5 }' > "$OUT/strike.txt"
fly "$OUT/s0" "$P" "$KS" "$OUT/strike.txt"
fly "$OUT/s1" "$P" "$KS" "$OUT/strike.txt" --modern --interp-alpha 0.5
if [ "$(sim "$OUT/h0" | grep -c 'player hit')" = 30 ] && diff <(sim "$OUT/h0") <(sim "$OUT/h1") >/dev/null &&
   diff <(sim "$OUT/s0") <(sim "$OUT/s1") >/dev/null && grep -q "kills" "$OUT/s1/log"; then ok sim
else bad sim "logs differ: $(diff <(sim "$OUT/h0") <(sim "$OUT/h1") | head -2) $(diff <(sim "$OUT/s0") <(sim "$OUT/s1") | head -2)"; fi

# far: the same viewpoint, 1x and 4x view distance
far() { RHD_DEBUG=1 "$BIN" --view --data "$D" --mission recon.s --cam free --pos 200000,3000,30000 --hpr 0,2800,0 \
    --headless --shot "$OUT/far$1.ppm" --res 2 --aspect 16:9 --view-dist "$1" 2>&1 | sed -n 's/^rhd: .*: \([0-9]*\) objects.*/\1/p'; }
n1=$(far 1); n4=$(far 4)
[ -n "$n1" ] && [ -n "$n4" ] && [ "$n4" -gt $((n1 * 3)) ] && ok "far ($n1 -> $n4 objects)" || bad far "$n1 -> $n4 objects"

# interp: the take-off roll at three alphas between frames 299 and 300
for a in 0 0.5 1; do fly "$OUT/i$a" "$P_DAY" "$K9" "$OUT/takeoff.txt" --res 2 --interp-alpha $a; done
if ! cmp -s "$OUT/i0/roll300.ppm" "$OUT/i0.5/roll300.ppm" && ! cmp -s "$OUT/i0.5/roll300.ppm" "$OUT/i1/roll300.ppm" &&
   ! cmp -s "$OUT/i0/roll300.ppm" "$OUT/i1/roll300.ppm" && cmp -s "$OUT/i1/roll300.ppm" "$OUT/r2/roll300.ppm"; then ok interp
else bad interp "alpha frames not distinct (or alpha 1 != no interpolation)"; fi
exit $fail
