#!/usr/bin/env bash
# Renderer regression: whole frames of the port's headless game against the original game run
# under unicorn with the same inputs (tests/render/emugame.py), pixel for pixel.
#
#   tests/render/run.sh [--refresh] [SCENARIO...]     (default: every tests/render/scenarios/*.txt)
#
# A scenario is a --flight script whose "FRAME shot NAME" lines name the frames to compare, with
# "# picks:" / "# keys:" header lines for the front end. The original's frames are cached in
# build/shots/render/emu/<scenario>/ (made on the first run or with --refresh; about 10 s per
# 100 frames). Prints "scenario/shot pixels" per frame; exit 1 if any differs. A "# dosbox: DIR"
# header also compares the shots with DOSBox captures of the original in build/shots/render/dosbox/DIR
# (4% fuzz for DOSBox's 6-to-8-bit palette scaling; skipped when absent).
#
# Needs python3 with unicorn (PY=..., tests/pyenv.sh), the user's su25/ data and
# build/re/SU25_NOPROT.EXE (tools/unexepack.py + tools/patch_protection.py).
set -uo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/../.." && pwd)"
. "$ROOT/tests/pyenv.sh"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
export SU25_DATA="${SU25_DATA:-$ROOT/su25}"
export SU25_NOPROT="${SU25_NOPROT:-$ROOT/build/re/SU25_NOPROT.EXE}"
REF="${RENDER_REF:-$ROOT/build/shots/render/emu}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

refresh=0
names=()
for a in "$@"; do
    case "$a" in
    --refresh) refresh=1 ;;
    *) names+=("$a") ;;
    esac
done
if [ ${#names[@]} = 0 ]; then
    for f in "$HERE"/scenarios/*.txt; do names+=("$(basename "$f" .txt)"); done
fi
[ -f "$SU25_NOPROT" ] || { echo "missing $SU25_NOPROT"; exit 1; }
"$PY" -c 'import unicorn' 2>/dev/null || { echo "no unicorn for $PY"; exit 1; }

fail=0
for name in "${names[@]}"; do
    scen="$HERE/scenarios/$name.txt"
    picks=$(sed -n 's/^# picks: *//p' "$scen")
    keys=$(sed -n 's/^# keys: *//p' "$scen")
    dosbox=$(sed -n 's/^# dosbox: *//p' "$scen")
    ref="$REF/$name"
    # the original's frames: regenerate when missing or older than the scenario
    if [ $refresh = 1 ] || [ ! -f "$ref/.done" ] || [ "$scen" -nt "$ref/.done" ]; then
        rm -rf "$ref"; mkdir -p "$ref"
        sed -E "s#^([0-9]+) shot (.*)#\1 shot $ref/\2.ppm#" "$scen" > "$OUT/$name.emu"
        if ! "$PY" "$HERE/emugame.py" --keys "$keys" --picks "$picks" --flight "$OUT/$name.emu" \
            > "$OUT/$name.emu.log" 2>&1; then
            tail -5 "$OUT/$name.emu.log"; echo "$name: emulator FAIL"; fail=1; continue
        fi
        touch "$ref/.done"
    fi
    sed -E "s#^([0-9]+) shot (.*)#\1 shot $OUT/$name.\2.ppm#" "$scen" > "$OUT/$name.fly"
    rm -f "$OUT/t.cfg"
    "$BIN" --data "$SU25_DATA" --screen frontend --headless --cfg "$OUT/t.cfg" --picks "$picks" \
        --keys "$keys" --flight "$OUT/$name.fly" --shot "$OUT/$name.end.ppm" >/dev/null 2>&1
    for r in "$ref"/*.ppm; do
        shot=$(basename "$r" .ppm)
        mine="$OUT/$name.$shot.ppm"
        if [ ! -f "$mine" ]; then echo "$name/$shot MISSING"; fail=1; continue; fi
        n=$(compare -metric AE "$r" "$mine" null: 2>&1 || true)
        echo "$name/$shot $n"
        [ "$n" = "0" ] || fail=1
        db="$ROOT/build/shots/render/dosbox/$dosbox/$shot.png"
        if [ -n "$dosbox" ] && [ -f "$db" ]; then
            n=$(compare -fuzz 4% -metric AE "$db" "$mine" null: 2>&1 || true)
            echo "$name/$shot dosbox $n"
            [ "$n" = "0" ] || fail=1
        fi
    done
done
exit $fail
