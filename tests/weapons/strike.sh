#!/usr/bin/env bash
# Headless strike: ARTIL.S (Destroy Artillery Site, 1991) with the p-series picks. The flight script
# parks the aircraft 100 units south of each of the five S-23 guns ("place", a test aid) and fires
# 25 cannon bursts at each; then Ctrl-Q. Checks: five kills scored in flight (+5 each, class +0x15),
# the overlay's kill hook makes it a success (brag picture, mission score 81), and a second run with
# AT-6 missiles from 1500 units scores a guided hit. Frames go to $WTEST_DIR (default build/wtest).
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="${WTEST_DIR:-$ROOT/build/wtest}"
mkdir -p "$OUT"
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"
KEYS="Enter,Enter,Enter,Enter,Down,Down,Down,Enter,Enter,Enter,Enter,Enter,Enter"
fail=0

# the S-23 positions with these picks (slot objects 1448..1452), relative to the start 238933,33048
awk -v out="$OUT" 'BEGIN {
    n = split("101450,60725 101706,60981 101194,60981 101002,60341 101898,60341", s, " "); f = 2
    for (i = 1; i <= n; i++) {
        split(s[i], p, ","); printf "%d place %d %d 0\n", f, p[1] - 238933, p[2] - 100 - 33048; f += 3
        for (k = 0; k < 25; k++) { printf "%d key Space\n", f; f += 3 }
        if (i == 1) printf "%d shot %s/strike_gun.ppm\n", f - 70, out
    }
    printf "%d key CtrlQ\n", f + 5 }' > "$OUT/strike.txt"
rm -f "$OUT/t.cfg"
log=$(SU_DEBRIEF_TRACE=1 "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
    --keys "$KEYS" --flight "$OUT/strike.txt" --shot "$OUT/strike_debrief.ppm" 2>&1)
over=$(grep "mission over" <<<"$log"); deb=$(grep "^debrief:" <<<"$log")
if [[ "$over" =~ "score 25, kills 0/0, fate 0" && "$deb" == "debrief: success 1 dead 0 picture brag mission score 81" ]]; then
    echo "strike_gun ok"
else
    echo "strike_gun FAIL: $over / $deb"; fail=1
fi

# AT-6 (station 9) from 1500 units at the first S-23: a guided launch and a direct hit
{
    echo "2 place -137483 26177 0"; echo "10 key Enter"
    for f in 12 13 14 15 16 17 18 19 20; do echo "$f key w"; done
    echo "30 key Space"; echo "200 key CtrlQ"
} > "$OUT/strike_at6.txt"
rm -f "$OUT/t.cfg"
log=$(SU_WPN_TRACE=1 "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
    --keys "$KEYS" --flight "$OUT/strike_at6.txt" --shot "$OUT/strike_at6.ppm" 2>&1)
if grep -q "launch def 1386 from 1 .* target 1451" <<<"$log" && grep -qE "detonate def 1386 direct 1 obj [0-9]+ \(id 1451 " <<<"$log"; then
    echo "strike_at6 ok"
else
    echo "strike_at6 FAIL: $(grep '^wpn' <<<"$log" | head -3)"; fail=1
fi

# RECON (p-series): the ammo dump next to the runway (object 24) fires 30 AA-8s at the parked player
# ("launch", a test aid): every one hits (player_take_hit d901), 14 of them damage a system (the
# AI draws random numbers in flight too: sites searching for targets, src/ai.c)
awk 'BEGIN { for (i = 0; i < 30; i++) printf "%d launch 24 1302\n", 20 + 40 * i; print "1300 key CtrlQ" }' > "$OUT/hits.txt"
rm -f "$OUT/t.cfg"
log=$(SU_WPN_TRACE=1 "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$P" \
    --keys "Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter" --flight "$OUT/hits.txt" --shot "$OUT/hits.ppm" 2>&1)
h=$(grep -c "player hit" <<<"$log"); d=$(grep -c "player damage system" <<<"$log")
last=$(grep "player damage system" <<<"$log" | tail -1)
if [[ $h == 30 && $d == 14 && "$last" == *"system 15 (now 1), hits 28" ]]; then
    echo "player_hits ok"
else
    echo "player_hits FAIL: $h hits, $d damaged, $last"; fail=1
fi
exit $fail
