#!/usr/bin/env bash
# HUD regression: compare the HUD pixels (HUD colour only, inside the 3D view) of DOSBox captures
# of the original with the port. Prints "name differing ref_px new_px" per case; exit 1 if any
# case differs.
#   tests/hud/regress.sh [--stage]
#
# Two kinds of cases:
#  - hudtest: tests/hud/hudtest.c draws hud_draw() alone for the raw state read off the capture
#    (fitted once: altitude/speed/heading/climb/thrust/G; "wpx=-1000" = waypoint to the left).
#    Covers every capture, including flight states the scripted port flight does not reproduce.
#  - game: the real binary (BIN, default build/cmake/sturmovik) replays the p-series session to
#    the cockpit (frame 0 = p9).
# References: build/shots/p9.png, build/shots/end/*.png, build/shots/render/cap2/*.png and
# build/shots/hud/*.png (see build/shots/hud/README.txt).
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHOTS="${SU25_SHOTS:-$ROOT/build/shots}"
[ -d "$SHOTS" ] || SHOTS="$(cd "$ROOT/../../.." 2>/dev/null && pwd)/build/shots" # from a worktree
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
stage=0; [ "${1:-}" = "--stage" ] && stage=1
fail=0
. "$ROOT/tests/pyenv.sh"
CMP="$PY $ROOT/tests/hud/hudcmp.py"

cc -std=c17 -O2 -I"$ROOT/src" -o "$OUT/hudtest" "$ROOT/tests/hud/hudtest.c" \
    "$ROOT"/src/{hud,raster,gfx,font,ealib,pic,exe,fixmath,rng,fm}.c -lm || exit 1

report() { # name ref new rect [ref HUD colour R,G,B]
    local r; r=$($CMP "$2" "$3" --rect "$4" --out "$OUT/$1_cmp.png" --color "${5:-255,255,85}" --newcolor 255,255,85)
    echo "$1 $r"
    [ "${r%% *}" = "0" ] || fail=1
    [ $stage = 1 ] && stage show --title "hud $1 (${r%% *} px)" --file "$OUT/$1_cmp.png" >/dev/null 2>&1
}

t() { # name ref view args...   (hudtest case; RGB=R,G,B in the environment: HUD colour of ref)
    local name="$1" ref="$SHOTS/$2" view="$3"; shift 3
    [ -f "$ref" ] || { echo "$name skipped (no $ref)"; return; }
    "$OUT/hudtest" "$ROOT/su25" "$OUT/$name.ppm" view="$view" "$@" || { echo "$name hudtest failed"; fail=1; return; }
    local rect=0,0,319,130; [ "$view" = cockpit ] || rect=0,0,319,198
    rect="${RECT:-$rect}"
    report "$name" "$ref" "$OUT/$name.ppm" "$rect" "${RGB:-}"
}

L=wpx=-1000
# parked on the runway (night, RECON 1991)
t p9            p9.png                    cockpit $L
t cap_cockpit   render/cap2/cockpit.png   cockpit $L
t cap_chase     render/cap2/chase.png     outside $L
t cap_side      render/cap2/side.png      outside $L
t cap_side2     render/cap2/side2.png     outside $L
t cap_front     render/cap2/front.png     outside $L
t cap_reverse   render/cap2/reverse.png   outside $L
t cap_over1000  render/cap2/over1000.png  outside $L
# in flight (end/README.txt)
t g05_climbing  end/g05_climbing.png      cockpit $L y=3166 spd=250 climb=250 thrust=100
t f05_crashing  end/f05_crashing.png      cockpit $L hdg=1440 climb=-400 thrust=100 g=418 sticky=36
# build/shots/hud (README.txt there)
t h01_parked    hud/h01_parked.png        cockpit $L
# X8: the boresight cross (y = cy + 44) is under the centre panel (88..215, 104..130)
RECT=0,0,319,103 t h02_zoom_x8 hud/h02_zoom_x8.png    cockpit $L zoom=9
RGB=255,85,255 t h03_color_prev  hud/h03_color_prev.png   cockpit $L color=13
# white HUD: only the sky part (the runway markings are white too)
RECT=0,0,319,60 RGB=255,255,255 t h04_color_next2 hud/h04_color_next2.png  cockpit $L color=15
t h05_nopanel   hud/h05_nopanel.png       nopanel $L
t h06_taccel    hud/h06_time_accel.png    cockpit $L tacc=1
t h07_weapon    hud/h07_weapon_next.png   cockpit $L def=0x153e rounds=2
t h08_weapon2   hud/h08_weapon_next2.png  cockpit $L def=0x1596 rounds=2
t h09_stick     hud/h09_stick.png         cockpit $L stickx=36 sticky=36
# hud_message_4s "OUT OF FUEL" (3bc8:01ce): a session with a su25.fmd whose fuel is 2 (h30 parked, h31
# 1 s after full throttle); red day HUD; above y 104 (the dashboard lamps share the red)
RECT=0,0,319,103 RGB=170,0,0 t h30_fuel_parked hud/h30_fuel_parked.png cockpit $L color=4
RECT=0,0,319,103 RGB=170,0,0 t h31_out_of_fuel hud/h31_out_of_fuel.png cockpit $L color=4 "msg=OUT OF FUEL"

# in flight (raw state fitted per frame): rolling, climb, then stalls with negative G and STALL
t h10_throttle_3s  hud/h10_throttle_3s.png  cockpit $L spd=24 climb=-13 thrust=60
t h11_rolling_25s  hud/h11_rolling_25s.png  cockpit $L y=30 spd=347 climb=-13 thrust=100
t h12_climb        hud/h12_climb.png        cockpit $L y=2052 spd=283 climb=276 thrust=100
t h13_climb2       hud/h13_climb2.png       cockpit $L y=3168 spd=247 climb=250 thrust=100
t h14_chase_flight hud/h14_chase_flight.png  outside $L outside_hud=0 y=3600 spd=240 thrust=100
t h15_cockpit_again hud/h15_cockpit_again.png cockpit $L y=3660 spd=237 climb=237 thrust=100
t h200_stall       hud/h200_stall.png       cockpit $L y=3660 spd=237 climb=-157 thrust=100 g=-1172 sticky=-108
t h201_stall       hud/h201_stall.png       cockpit $L y=3429 spd=219 hdg=1440 climb=-223 thrust=100 g=-1104 sticky=-108 status=7
t h202_stall       hud/h202_stall.png       cockpit $L y=3234 spd=228 hdg=1440 climb=-183 thrust=100 sticky=-108 status=7
t h203_stall       hud/h203_stall.png       cockpit $L y=3102 spd=237 hdg=1440 climb=-52 thrust=100 sticky=-108 status=7
t h204_stall       hud/h204_stall.png       cockpit $L y=3135 spd=256 hdg=1440 climb=119 thrust=100 g=-110 sticky=-108
t h205_stall       hud/h205_stall.png       cockpit $L y=3363 spd=237 climb=237 thrust=100 g=-814 sticky=-108
t h206_stall       hud/h206_stall.png       cockpit $L y=3561 spd=228 climb=105 thrust=100 g=-1258 sticky=-108
t h207_stall       hud/h207_stall.png       cockpit $L y=3561 spd=219 climb=-144 thrust=100 sticky=-108 status=7
t h208_stall       hud/h208_stall.png       cockpit $L y=3330 spd=237 hdg=1440 climb=-249 thrust=100 sticky=-108 status=7
t h209_stall       hud/h209_stall.png       cockpit $L y=3102 spd=247 hdg=1440 climb=-209 thrust=100 sticky=-108 status=7
t h210_stall       hud/h210_stall.png       cockpit $L y=2970 spd=265 hdg=1440 climb=-13 thrust=100 g=-528 sticky=-108
t h211_stall       hud/h211_stall.png       cockpit $L y=3135 spd=247 hdg=1440 climb=224 thrust=100 g=-1238 sticky=-108
t h212_stall       hud/h212_stall.png       cockpit $L y=3363 spd=237 climb=197 thrust=100 g=-1258 sticky=-108
t h213_stall       hud/h213_stall.png       cockpit $L y=3462 spd=219 climb=-26 thrust=100 g=-1184 sticky=-108 status=7
t h214_stall       hud/h214_stall.png       cockpit $L y=3330 spd=219 climb=-223 thrust=100 sticky=-108 status=7
t h215_stall       hud/h215_stall.png       cockpit $L y=3102 spd=237 hdg=1440 climb=-236 thrust=100 sticky=-108 status=7
t h216_stall       hud/h216_stall.png       cockpit $L y=2904 spd=256 hdg=1440 climb=-144 thrust=100 g=-74 sticky=-108
t h217_stall       hud/h217_stall.png       cockpit $L y=2904 spd=256 hdg=1440 climb=119 thrust=100 g=-800 sticky=-108
t h218_stall       hud/h218_stall.png       cockpit $L y=3102 spd=247 climb=237 thrust=100 g=-1258 sticky=-108
t h219_stall       hud/h219_stall.png       cockpit $L y=3297 spd=228 climb=105 thrust=100 g=-1258 sticky=-108

# the real game: p-series session to the cockpit, frame 0 = p9
if [ -x "$BIN" ]; then
    Z="0,0,0,0,0,0,0,0,0,0,0,0"
    echo "0 shot $OUT/game_p9.ppm" > "$OUT/flight.txt"
    echo "2 key CtrlQ" >> "$OUT/flight.txt"
    "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "5,0,1,20,0,2,6,1,$Z,0,0,0,15" \
        --keys "Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter" \
        --flight "$OUT/flight.txt" --shot "$OUT/end.ppm" >/dev/null 2>&1
    if [ -f "$OUT/game_p9.ppm" ]; then report game_p9 "$SHOTS/p9.png" "$OUT/game_p9.ppm" 0,0,319,130
    else echo "game_p9 no frame"; fail=1; fi
else
    echo "game_p9 skipped (no $BIN)"
fi
exit $fail
