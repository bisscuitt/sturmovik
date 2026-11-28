#!/bin/sh
# Weapons tests: src/geom.c and the pure parts of src/weapons.c against the original routines under
# unicorn (tests/weapons/wtest.py), then a headless strike: the player kills mission targets with
# missiles and bombs and the debrief reports the kills (tests/weapons/strike.sh).
#
#   tests/weapons/run.sh [emu [-n N] [-s SEED] | strike]   (default: both)
#
# Needs python3 with unicorn (PY=/path/to/venv/python), the user's game data and an unpacked EXE
# (SU25_DATA, default $REPO/su25; SU25_UNP, default build/re/SU25_UNP.EXE).
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
PY=${PY:-${PYTHON:-python3}}
: "${SU25_DATA:=$REPO/su25}"
: "${SU25_UNP:=$REPO/build/re/SU25_UNP.EXE}"
OUT=${WTEST_DIR:-$REPO/build/wtest}
mkdir -p "$OUT"
SRCS="$(ls "$REPO"/src/*.c | grep -v '/main\.c$') $(ls "$REPO"/third_party/*/*.c 2>/dev/null || true)"
CFLAGS="-O1 -g -std=gnu17 -Wall -Wextra -Wno-unused-parameter -I$REPO/src"
export SU25_DATA SU25_UNP WSHIM="$OUT/libwshim.so"
what=${1:-all}
[ $# -gt 0 ] && shift
if [ "$what" = all ] || [ "$what" = emu ]; then
    cc $CFLAGS -shared -fPIC -w $(pkg-config --cflags sdl3) -o "$OUT/libwshim.so" "$HERE/wshim.c" $SRCS $(pkg-config --libs sdl3) -lm
    "$PY" "$HERE/wtest.py" "$@"
fi
if [ "$what" = all ] || [ "$what" = strike ]; then
    "$HERE/strike.sh"
fi
