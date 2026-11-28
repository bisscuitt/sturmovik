#!/usr/bin/env bash
# Front-end regression: replay key/RNG scripts in the new engine (headless) and compare each frame
# with a DOSBox capture of the original. Prints "name pixels" per case; exit 1 if any differs.
#   tools/frontend_regress.sh [--stage]     (--stage also posts each side-by-side to agent-stage)
#
# References: build/shots/p1..p8.png (empty cfg; see docs/plan.md) and build/shots/fe/*.png
# (captured with tests/frontend/ranked.cfg: slot 0 Ivan, Captain, 1992, all medals; slot 1 Pyotr,
# Colonel). --picks supplies the results of the game's RNG calls in call order (weather, face x/y,
# day, month, 3 stories, then mission variant and random location picks).
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/build/cmake/sturmovik"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
stage=0; [ "${1:-}" = "--stage" ] && stage=1
fail=0

run() { # name ref cfg picks keys
    local name="$1" ref="$2" cfg="$3" picks="$4" keys="$5"
    [ -f "$ref" ] || { echo "$name skipped (no $ref)"; return; }
    rm -f "$OUT/t.cfg"; [ -n "$cfg" ] && cp "$cfg" "$OUT/t.cfg"
    "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$picks" \
        --keys "$keys" --shot "$OUT/$name.ppm" >/dev/null 2>&1
    convert "$OUT/$name.ppm" "$OUT/$name.png"
    local n; n=$(compare -fuzz 4% -metric AE "$ref" "$OUT/$name.png" null: 2>&1 || true)
    echo "$name $n"
    [ "$n" = "0" ] || fail=1
    [ $stage = 1 ] && "$ROOT/tools/shotdiff.sh" "$ref" "$OUT/$name.ppm" "regress $name" >/dev/null
}

S="$ROOT/build/shots"; R="$ROOT/tests/frontend/ranked.cfg"
# mission_init consumes 12 values before the first placement pick: rand16 (reseed), the player's
# brain (rand_bits 4) and 2 per dynamic object of the world file (5 trucks in 1991.w and 1992.w)
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"   # p3 Pravda + RECON airbases 0/0, variant 0, location 15 (Lieskau)
run p1_roster_edit  "$S/p1.png" "" "$P" "Enter"
run p2_roster_new   "$S/p2.png" "" "$P" "Enter,Enter"
run p3_pravda       "$S/p3.png" "" "$P" "Enter,Enter,Enter"
run p4_missions     "$S/p4.png" "" "$P" "Enter,Enter,Enter,Enter"
run p5_briefing     "$S/p5.png" "" "$P" "Enter,Enter,Enter,Enter,Enter"
run p6_briefing2    "$S/p6.png" "" "$P" "Enter,Enter,Enter,Enter,Enter,Enter"
run p7_map          "$S/p7.png" "" "$P" "Enter,Enter,Enter,Enter,Enter,Enter,Enter"
run p8_loadout      "$S/p8.png" "" "$P" "Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter"

F="$S/fe"
run e1_pravda92     "$F/e1.png"  "$R" "5,1,1,24,3,2,2,7" ""
run e2_roster_capt  "$F/e2.png"  "$R" "5" "Esc"
run e3_roster_pg2   "$F/e3.png"  "$R" "5" "Esc,PgDn"
run e4_roster_col   "$F/e4.png"  "$R" "5" "Esc,PgDn,PgUp,Down"
run e5_delete_popup "$F/e5.png"  "$R" "5" "Esc,PgDn,PgUp,Down,d"
run e6_roster_empty "$F/e6.png"  "$R" "5" "Esc,PgDn,PgUp,Down,d,n,Down"
run e8_missions92   "$F/e8.png"  "$R" "5" "Esc,Enter,Enter"
run e9_missions_sel "$F/e9.png"  "$R" "5" "Esc,Enter,Enter,Down,Down"
run e10_brief_fuel  "$F/e10.png" "$R" "5" "Esc,Enter,Enter,Down,Down,Enter"
run e11_brief_fuel2 "$F/e11.png" "$R" "5" "Esc,Enter,Enter,Down,Down,Enter,PgDn"
run e12_loadout_cpt "$F/e12.png" "$R" "5" "Esc,Enter,Enter,Down,Down,Enter,PgDn,Enter,Enter"
B="Enter,Down,Down,Enter"
run h1_brief_fuel   "$F/h1.png"  "$R" "0,0,0,0,0,0,1,2,$Z,1,0" "$B"
run h2_map92        "$F/h2.png"  "$R" "0,0,0,0,0,0,1,2,$Z,1,0" "$B,Enter,Enter"
run h3_loadout      "$F/h3.png"  "$R" "0,0,0,0,0,0,1,2,$Z,1,0" "$B,Enter,Enter,Enter"
run h4_loadout_up   "$F/h4.png"  "$R" "0,0,0,0,0,0,1,2,$Z,1,0" "$B,Enter,Enter,Enter,Left,Left,Up"
run h5_loadout_dn   "$F/h5.png"  "$R" "0,0,0,0,0,0,1,2,$Z,1,0" "$B,Enter,Enter,Enter,Left,Left,Up,Right,Right,Right,Down,Down"
exit $fail
