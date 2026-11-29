#!/usr/bin/env bash
# Front-end regression: replay key/RNG scripts in the new engine (headless) and compare each frame
# with a DOSBox capture of the original. Prints "name pixels" per case; exit 1 if any differs.
#   tools/frontend_regress.sh [--stage]     (--stage also posts each side-by-side to agent-stage)
#
# References: build/shots/p1..p8.png (empty cfg; see docs/plan.md) and build/shots/fe/*.png
# (captured with tests/frontend/ranked.cfg: slot 0 Ivan, Captain, 1992, all medals; slot 1 Pyotr,
# Colonel), and build/shots/end/*.png (end of mission, --screen debrief; cfgs and key sequences in
# its README.txt). --picks supplies the results of the game's RNG calls in call order (weather,
# face x/y, day, month, 3 stories, then mission_init's calls and the placement picks).
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
stage=0; [ "${1:-}" = "--stage" ] && stage=1
fail=0

cmp_ref() {
    local name="$1" ref="$2"
    convert "$OUT/$name.ppm" "$OUT/$name.png"
    local n; n=$(compare -fuzz 4% -metric AE "$ref" "$OUT/$name.png" null: 2>&1 || true)
    echo "$name $n"
    [ "$n" = "0" ] || fail=1
    [ $stage = 1 ] && "$ROOT/tools/shotdiff.sh" "$ref" "$OUT/$name.ppm" "regress $name" >/dev/null
}

rund() { # name ref cfg picks end debrief-picks keys [mission [extra args]]   (--screen debrief)
    local name="$1" ref="$2" cfg="$3" picks="$4" end="$5" dpicks="$6" keys="$7" mission="${8:-0}"
    [ -f "$ref" ] || { echo "$name skipped (no $ref)"; return; }
    cp "$cfg" "$OUT/t.cfg"
    "$BIN" --data "$ROOT/su25" --screen debrief --mission "$mission" --headless --cfg "$OUT/t.cfg" --picks "$picks" \
        --end "$end" --debrief-picks "$dpicks" --keys "$keys" --shot "$OUT/$name.ppm" "${@:9}" >/dev/null 2>&1
    cmp_ref "$name" "$ref"
}

run() { # name ref cfg picks keys
    local name="$1" ref="$2" cfg="$3" picks="$4" keys="$5"
    [ -f "$ref" ] || { echo "$name skipped (no $ref)"; return; }
    rm -f "$OUT/t.cfg"; [ -n "$cfg" ] && cp "$cfg" "$OUT/t.cfg"
    "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$picks" \
        --keys "$keys" --shot "$OUT/$name.ppm" >/dev/null 2>&1
    cmp_ref "$name" "$ref"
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

# End of mission (build/shots/end, see its README.txt): RECON 1991, Jr. Lieutenant (jrlt91.cfg) or
# with promotion points 0x7000 (promo91.cfg). Without Pravda, mission_init makes 13 calls before
# the airbase picks (rand16, weather, player brain, 10 for the world's trucks); then airbases 0/0,
# variant, location. --debrief-picks feed the report's own random texts (landing story
# random(5), damage report rand_bits(2) / random(3)).
D="$S/end"; J="$D/jrlt91.cfg"; Q="$D/promo91.cfg"; Z13="$Z,0"
A="$Z13,0,0,2,9"     # ammo dump near Boxberg, Ctrl-Q on the runway
rund a06_solitude   "$D/a06_guard_pic.png"        "$J" "$A" ctrlq "0,1" ""
rund a07_outcome_p1 "$D/a07_outcome_p1.png"       "$J" "$A" ctrlq "0,1" "Enter"
rund a08_outcome_p2 "$D/a08_outcome_p2.png"       "$J" "$A" ctrlq "0,1" "Enter,PgDn"
rund a08_outcome_p3 "$D/a08_outcome_p3.png"       "$J" "$A" ctrlq "0,1" "Enter,PgDn,PgDn"
rund a09_missions   "$D/a09_return_missions.png"  "$J" "$A" ctrlq "0,1" "Enter,PgDn,PgDn,Enter"
B="$Z13,0,0,2,15"    # ammo dump near Lieskau, shift-C on the runway
rund b08_eject_p1   "$D/b08_outcome_p1.png"       "$J" "$B" eject "" "Enter"
rund b09_eject_p3   "$D/b09_outcome_p3.png"       "$J" "$B" eject "" "Enter,PgDn,PgDn"
rund c04_funeral    "$D/c04_funeral.png"          "$J" "$B" crash "" ""
rund c05_roster     "$D/c05_roster_after_death.png" "$J" "$B" crash "" "Enter"
H="$Z13,0,0,1,12"    # hangar near Lieberose, promotion offered
rund d06_promotion  "$D/d06_promotion_offer.png"  "$Q" "$H" ctrlq "1" "Enter"
rund d07_promo_p1   "$D/d07_outcome_p1.png"       "$Q" "$H" ctrlq "1" "Enter,y"
rund d08_promo_p2   "$D/d08_outcome_p2.png"       "$Q" "$H" ctrlq "1" "Enter,y,PgDn"
rund d08_promo_p3   "$D/d08_outcome_p3.png"       "$Q" "$H" ctrlq "1" "Enter,y,PgDn,PgDn"
G="$Z13,0,0,1,18"    # hangar near WeiBwasser, ejected in the air
rund g08_chute_p1   "$D/g08_outcome_p1.png"       "$J" "$G" chute "1" "Enter"
rund g09_chute_p2   "$D/g09_outcome_p2.png"       "$J" "$G" chute "1" "Enter,PgDn"
rund g09_chute_p3   "$D/g09_outcome_p3.png"       "$J" "$G" chute "1" "Enter,PgDn,PgDn"
# Success path: captured with build/re/SU25_SCORE10K.EXE (mission_debrief's raw score forced to
# 10000, see README.txt) and mirrored here with --raw-score 10000. Lt. Colonel (tier 3): RECON 1991
# 10000/2 (wrong base) *5/5 *80% = 4000, SHIP 1993 *130% = 6500 -> Soviet Hero's medal.
L="$D/ltcol91.cfg"; L3="$D/ltcol93.cfg"; K="--raw-score 10000"
H2="$Z13,0,0,1,16"   # hangar near Altdobern
rund s06_brag       "$D/s06_brag.png"             "$L" "$H2" ctrlq "1" ""                       0 $K
rund s07_promo_medal "$D/s07_promotion_offer.png" "$L" "$H2" ctrlq "1" "Enter"                  0 $K
rund s08_success_p1 "$D/s08_outcome_p1.png"       "$L" "$H2" ctrlq "1" "Enter,y"                0 $K
rund s09_success_p2 "$D/s09_outcome_p2.png"       "$L" "$H2" ctrlq "1" "Enter,y,PgDn"           0 $K
rund s10_success_p3 "$D/s10_outcome_p3.png"       "$L" "$H2" ctrlq "1" "Enter,y,PgDn,PgDn"      0 $K
rund s11_missions   "$D/s11_after_return.png"     "$L" "$H2" ctrlq "1" "Enter,y,PgDn,PgDn,Enter" 0 $K
Z11="0,0,0,0,0,0,0,0,0,0,0"   # 1993.w has 4 trucks: 11 calls before the first pick
SH="$Z11,0,0,0"      # SHIP (0x8b): airbases 0/0, variant 0
rund q07_square     "$D/q07_square.png"           "$L3" "$SH" ctrlq "1" ""                      29 $K
rund q08_offer      "$D/q08_promotion_offer.png"  "$L3" "$SH" ctrlq "1" "Enter"                 29 $K
rund q09_ship_p1    "$D/q09_outcome_p1.png"       "$L3" "$SH" ctrlq "1" "Enter,n"               29 $K
rund q10_ship_p2    "$D/q10_outcome_p2.png"       "$L3" "$SH" ctrlq "1" "Enter,n,PgDn"          29 $K
rund q11_ship_p3    "$D/q11_outcome_p3.png"       "$L3" "$SH" ctrlq "1" "Enter,n,PgDn,PgDn"     29 $K
rund q12_missions93 "$D/q12_after_return.png"     "$L3" "$SH" ctrlq "1" "Enter,n,PgDn,PgDn,Enter" 29 $K
exit $fail
