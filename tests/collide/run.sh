#!/bin/sh
# Collision tests: the C port (src/collide.c) against the original seg 32e6 and the runway helpers
# 1068:7c52/7cdb/7d7e under unicorn, on real missions (tests/collide/coltest.py), plus a closed-loop
# flight check with the flight model (tests/collide/colfly.c).
#
#   tests/collide/run.sh [emu [missions...] [-n N] [-s SEED] | fly]   (default: both)
#
# Needs python3 with unicorn (PY=/path/to/venv/python), the user's game data and an unpacked EXE:
#   SU25_DATA  dir with SU25.EXE and the SU25.0..9 archives (default $REPO/su25)
#   SU25_UNP   unpacked EXE for the emulator (default build/re/SU25_UNP.EXE; tools/unexepack.py makes it)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
. "$REPO/tests/pyenv.sh"
: "${SU25_DATA:=$REPO/su25}"
: "${SU25_UNP:=$REPO/build/re/SU25_UNP.EXE}"
OUT=${COLTEST_DIR:-$REPO/build/coltest}
mkdir -p "$OUT"
SRCS="$REPO/src/collide.c $REPO/src/mission.c $REPO/src/overlay.c $REPO/src/x86.c $REPO/src/career.c $REPO/src/platform_os.c $REPO/src/ealib.c \
$REPO/src/exe.c $REPO/src/rng.c $REPO/src/fixmath.c $REPO/src/fm.c"
CFLAGS="-O1 -g -std=gnu17 -Wall -Wextra -Wno-unused-parameter -I$REPO/src"
export SU25_DATA SU25_UNP COLSHIM="$OUT/libcolshim.so"
what=${1:-all}
[ $# -gt 0 ] && shift
if [ "$what" = all ] || [ "$what" = emu ]; then
    cc $CFLAGS -shared -fPIC -DCOLLIDE_TEST -o "$OUT/libcolshim.so" "$HERE/colshim.c" $SRCS
    "$PY" "$HERE/coltest.py" "$@"
fi
if [ "$what" = all ] || [ "$what" = fly ]; then
    cc $CFLAGS -o "$OUT/colfly" "$HERE/colfly.c" $SRCS -lm
    "$OUT/colfly" "$SU25_DATA"
fi
