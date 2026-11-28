#!/usr/bin/env bash
# Build the engine and run every test suite; print a PASS/FAIL table; exit 1 if any suite failed.
#
#   tests/run_all.sh [--quick] [--no-build] [--only NAME[,NAME...]] [--list]
#
#   --quick       skip the slow suites (marked slow in --list; about 100 s each)
#   --no-build    use the existing build/cmake/sturmovik
#   --only NAMES  run just these suites (names as in the table)
#   (per-suite logs go to build/test-logs, or $TEST_LOGS; failing suites print their tail)
#
# Needs the user's game data in su25/ and the extracted/derived files under build/ (README, "Running
# the tests"). The emulator suites (marked emu) compare the port against the original code under
# unicorn: they need a Python with unicorn (PY=..., or .venv from tools/setup-test-env.sh) and
# build/re/SU25_UNP.EXE; without unicorn they are SKIPped, not failed.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
. "$ROOT/tests/pyenv.sh"
export PY PYTHON BIN="${BIN:-$ROOT/build/cmake/sturmovik}"

quick=0 build=1 only="" list=0
LOGDIR="${TEST_LOGS:-$ROOT/build/test-logs}"
while [ $# -gt 0 ]; do
    case "$1" in
    --quick) quick=1 ;;
    --no-build) build=0 ;;
    --only) shift; only=",$1," ;;
    --list) list=1 ;;
    -h|--help) sed -n '2,13p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
    *) echo "unknown option $1 (try --help)" >&2; exit 2 ;;
    esac
    shift
done

# name | flags (slow, emu) | command
SUITES=(
"frontend      |      |tools/frontend_regress.sh"
"title         |      |tests/title/run.sh"
"game          |      |tests/game/run.sh"
"inflight      |      |NO_SUBSUITES=1 tests/game/inflight_regress.sh"
"hud           |      |tests/hud/regress.sh"
"cockpit       | slow |tests/cockpit/regress.sh"
"pad           |      |tests/pad/run.sh"
"save          |      |tests/save/run.sh"
"strike        |      |tests/weapons/strike.sh"
"ai-fly        |      |tests/ai/run.sh fly"
"modern        |      |tests/modern/run.sh"
"fm            | emu  |tests/fm/run.sh"
"collide       | emu  |tests/collide/run.sh"
"sound         | emu  |tests/sound/compare.sh"
"weapons       | emu  |tests/weapons/run.sh"
"ai            | emu  |tests/ai/run.sh"
"render        | emu  |tests/render/run.sh"
)

if [ $list = 1 ]; then printf '%s\n' "${SUITES[@]}"; exit 0; fi

have_unicorn=0
"$PY" -c 'import unicorn' >/dev/null 2>&1 && have_unicorn=1
mkdir -p "$LOGDIR"

names=(); results=(); times=()
record() { names+=("$1"); results+=("$2"); times+=("$3"); }

if [ $build = 1 ]; then
    echo "== build (cmake)"
    t0=$SECONDS
    if cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release >"$LOGDIR/build.log" 2>&1 &&
       cmake --build build/cmake -j"$(nproc)" >>"$LOGDIR/build.log" 2>&1; then
        warn=$(grep -c 'warning:' "$LOGDIR/build.log" || true)
        record build PASS $((SECONDS - t0))
        [ "$warn" -gt 0 ] && echo "   $warn compiler warning(s), see $LOGDIR/build.log"
    else
        tail -20 "$LOGDIR/build.log"
        record build FAIL $((SECONDS - t0))
        printf '\n%-14s %-6s %s\n' suite result seconds
        printf '%-14s %-6s %s\n' build FAIL $((SECONDS - t0))
        echo "build failed; suites not run"
        exit 1
    fi
fi
[ -x "$BIN" ] || { echo "no binary at $BIN (run without --no-build)" >&2; exit 1; }

for entry in "${SUITES[@]}"; do
    IFS='|' read -r name flags cmd <<<"$entry"
    name=${name// /}; flags=${flags// /}
    if [ -n "$only" ] && [[ "$only" != *",$name,"* ]]; then continue; fi
    if [ $quick = 1 ] && [[ "$flags" == *slow* ]]; then record "$name" SKIP 0; continue; fi
    if [[ "$flags" == *emu* ]]; then
        if [ $have_unicorn = 0 ]; then record "$name" "SKIP*" 0; continue; fi
        if [ ! -f "${SU25_UNP:-$ROOT/build/re/SU25_UNP.EXE}" ]; then record "$name" "SKIP**" 0; skipunp=1; continue; fi
    fi
    echo "== $name: $cmd"
    t0=$SECONDS
    # run through sh -c so that "VAR=x cmd" prefixes work
    if bash -c "$cmd" >"$LOGDIR/$name.log" 2>&1; then rc=0; else rc=$?; fi
    dt=$((SECONDS - t0))
    # a few scripts print FAIL/DIFF lines; treat those as failures even with exit 0
    if [ $rc = 0 ] && grep -qE '(^| )(FAIL|FAILED|DIFF)( |:|$)' "$LOGDIR/$name.log"; then rc=1; fi
    if [ $rc = 0 ]; then record "$name" PASS $dt
    else
        record "$name" FAIL $dt
        echo "-- last lines of $LOGDIR/$name.log"
        tail -12 "$LOGDIR/$name.log" | sed 's/^/   /'
    fi
done

echo
printf '%-14s %-6s %s\n' suite result seconds
fail=0 npass=0
for i in "${!names[@]}"; do
    printf '%-14s %-6s %s\n' "${names[$i]}" "${results[$i]}" "${times[$i]}"
    case "${results[$i]}" in PASS) npass=$((npass + 1)) ;; FAIL) fail=$((fail + 1)) ;; esac
done
[ $have_unicorn = 0 ] \
    && echo "* skipped: no Python with unicorn (tools/setup-test-env.sh, or PY=...)"
[ "${skipunp:-0}" = 1 ] && echo "** skipped: build/re/SU25_UNP.EXE missing (python3 tools/unexepack.py su25/SU25.EXE build/re/SU25_UNP.EXE)"
echo
if [ $fail = 0 ]; then echo "ALL PASS ($npass passed)"; else echo "$fail FAILED ($npass passed); logs in $LOGDIR"; fi
exit $((fail > 0))
