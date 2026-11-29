#!/bin/sh
# AI tests: the C port (src/ai.c, src/aimath.c) against the original seg 1068 AI under unicorn
# (tests/ai/aitest.py: math helpers, ai_think on random scenes, the scheduler with detection and
# intercepts), and headless flights with the AI running (tests/ai/aifly.sh).
#
#   tests/ai/run.sh [emu] [math|think|sched|all] [-n N] [-s SEED] [-v] [-t TRIAL]   (default: emu all)
#   tests/ai/run.sh fly                                                         (headless flights only)
#
# Needs python3 with unicorn (PY=/path/to/venv/python), the user's game data and an unpacked EXE:
#   SU25_DATA  dir with SU25.EXE (default $REPO/su25)
#   SU25_UNP   unpacked EXE for the emulator (default build/re/SU25_UNP.EXE; tools/unexepack.py makes it)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
. "$REPO/tests/pyenv.sh"
: "${SU25_DATA:=$REPO/su25}"
: "${SU25_UNP:=$REPO/build/re/SU25_UNP.EXE}"
OUT=${AITEST_DIR:-$REPO/build/aitest}
mkdir -p "$OUT"
SRCS="$REPO/src/ai.c $REPO/src/aimath.c $REPO/src/collide.c $REPO/src/mission.c $REPO/src/overlay.c $REPO/src/x86.c \
$REPO/src/career.c $REPO/src/platform_os.c $REPO/src/ealib.c $REPO/src/exe.c $REPO/src/rng.c $REPO/src/fixmath.c $REPO/src/fm.c"
CFLAGS="-O1 -g -std=gnu17 -Wall -Wextra -Wno-unused-parameter -I$REPO/src"
export SU25_DATA SU25_UNP AISHIM="$OUT/libaishim.so"
if [ "${1:-}" = fly ]; then exec "$HERE/aifly.sh"; fi
[ "${1:-}" = emu ] && shift
cc $CFLAGS -shared -fPIC -DAI_TEST -o "$OUT/libaishim.so" "$HERE/aishim.c" $SRCS
"$PY" "$HERE/aitest.py" "$@"
