#!/bin/sh
# Flight-model trace tests: the C port (src/fm.c) against the original 34b6 code under unicorn.
#
#   tests/fm/run.sh [unit [N] | scen [name...] | csv NAME OUT.csv]   (default: unit 200 + all scenarios)
#
# Needs python3 with unicorn (PY=/path/to/venv/python), the user's game data and an unpacked EXE:
#   SU25_DATA  dir with SU25.EXE (default ../su25 next to the repo, or $REPO/su25)
#   SU25_UNP   unpacked EXE for the emulator (default build/re/SU25_UNP.EXE; tools/unexepack.py makes it)
#   FMD, FME   su25.fmd / su25.fme (default build/assets/)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
. "$REPO/tests/pyenv.sh"
: "${SU25_DATA:=$REPO/su25}"
: "${SU25_UNP:=$REPO/build/re/SU25_UNP.EXE}"
: "${FMD:=$REPO/build/assets/su25.fmd}"
: "${FME:=$REPO/build/assets/su25.fme}"
OUT=${FMSHIM_DIR:-$REPO/build/fmtest}
mkdir -p "$OUT"
cc -O1 -g -std=c17 -Wall -Wno-unused-parameter -shared -fPIC -DFM_TEST -I"$REPO/src" \
    -o "$OUT/libfmshim.so" "$HERE/fmshim.c" "$REPO/src/fm.c" "$REPO/src/fixmath.c" "$REPO/src/exe.c" "$REPO/src/rng.c"
export SU25_DATA SU25_UNP FMD FME FMSHIM="$OUT/libfmshim.so"
if [ $# -eq 0 ]; then
    "$PY" "$HERE/fmtrace.py" unit 200
    "$PY" "$HERE/fmtrace.py" scen
else
    "$PY" "$HERE/fmtrace.py" "$@"
fi
