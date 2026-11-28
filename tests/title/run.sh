#!/usr/bin/env bash
# Title sequence (maybe_title_sequence 2f5e:2c44) against DOSBox captures of the original.
# Each case renders the title headless (--ticks 2) up to the clock fitted to the capture and
# compares the whole frame. Prints "name pixels"; exit 1 if a case exceeds its limit.
#   tests/title/run.sh [--stage]
# References: build/shots/title/tNN.png (see its README.txt). The animation is time-driven: the
# hammer, sickle and credits are exact; while the Su-25 or the Hellfire move fast the original's
# frame times (not reproducible) leave a few pixels, hence the per-case limits.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHOTS="${SU25_SHOTS:-$ROOT/build/shots}"
[ -d "$SHOTS/title" ] || SHOTS="$(cd "$ROOT/../../.." 2>/dev/null && pwd)/build/shots" # from a worktree
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
DATA="${SU25_DATA:-$ROOT/su25}"
[ -d "$DATA" ] || DATA="$(cd "$ROOT/../../.." 2>/dev/null && pwd)/su25"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
stage=0; [ "${1:-}" = "--stage" ] && stage=1
fail=0

run() { # name ticks limit
    local ref="$SHOTS/title/$1.png"
    [ -f "$ref" ] || { echo "$1 skipped (no $ref)"; return; }
    "$BIN" --data "$DATA" --screen title --headless --ticks 2 --title-at "$2" --shot "$OUT/$1.ppm" >/dev/null 2>&1
    convert "$OUT/$1.ppm" "$OUT/$1.png"
    local n; n=$(compare -fuzz 4% -metric AE "$ref" "$OUT/$1.png" null: 2>&1 || true)
    echo "$1 $n"
    [ "$n" -le "$3" ] 2>/dev/null || fail=1
    [ $stage = 1 ] && "$ROOT/tools/shotdiff.sh" "$ref" "$OUT/$1.ppm" "title $1" >/dev/null
}

run t01 474 4      # hammer and sickle enter at the screen edges
run t04 2064 4
run t10 5120 120   # the target rises, the Su-25 far away
run t22 11432 8    # hammer and sickle together, the Su-25 passing overhead
run t32 16624 40   # moving up and left, credits
run t35 18162 0    # credits
run t36 18690 0
run t37 19202 0
run t38 19730 0
run t39 20242 0
run t40 20770 0
exit $fail
