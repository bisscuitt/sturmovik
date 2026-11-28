#!/usr/bin/env bash
# Readable save files: sturmovik --export-save / --import-save must round-trip su25.cfg byte for
# byte. Files: the reference cfgs of the end-of-mission captures (build/shots/end/*.cfg, saved by
# the original), cfgs the port writes in scripted runs (a new pilot, a mission flown, a pilot
# killed: its slot keeps the old name's bytes), and random bytes (garbage name tails, names
# without a NUL). Also: a hand edit of the text, a broken text, and [save] text_copy.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
fail=0
ok() { echo "ok   $*"; }
bad() { echo "FAIL: $*"; fail=1; }

Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"   # tools/frontend_regress.sh p-series: RECON 1991 at night
K9="Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter"
game() { # name flight-lines [extra keys]: a scripted run from an empty roster, keeps its cfg
    printf '%b' "$2" > "$OUT/$1.txt"
    "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/$1.cfg" --picks "$P" \
        --keys "$K9${3:+,$3}" --flight "$OUT/$1.txt" --shot "$OUT/$1.ppm" >/dev/null 2>&1
}
game flown "0 key 5\n430 stick 0 70\n470 stick 0 0\n650 key g\n800 key CtrlQ\n"
game crashed "0 key 5\n430 stick 0 70\n470 stick 0 0\n700 stick 0 -110\n2000 end\n" "Enter"
# random files (magic kept) and an all-0xff one: every field at its extreme, names without a NUL
for i in 1 2 3; do
    head -c 235 /dev/urandom > "$OUT/rand$i.cfg"
    printf '\xbb' | dd of="$OUT/rand$i.cfg" conv=notrunc status=none
done
head -c 235 /dev/zero | tr '\0' '\377' > "$OUT/ff.cfg"
printf '\xbb' | dd of="$OUT/ff.cfg" conv=notrunc status=none
# a short name over an older, longer one (as the original's strcpy leaves it)
cp "$OUT/flown.cfg" "$OUT/tail.cfg"
printf 'Ivan\0vich the Terrible' | dd of="$OUT/tail.cfg" bs=1 seek=12 conv=notrunc status=none

files=("$ROOT"/build/shots/end/*.cfg "$OUT"/flown.cfg "$OUT"/crashed.cfg "$OUT"/rand*.cfg "$OUT"/ff.cfg "$OUT"/tail.cfg)
n=0
for f in "${files[@]}"; do
    [ -f "$f" ] || { bad "missing $f"; continue; }
    b=$(basename "$f" .cfg)
    "$BIN" --cfg "$f" --export-save "$OUT/$b.txt" &&
    "$BIN" --cfg "$OUT/$b.back.cfg" --import-save "$OUT/$b.txt" &&
    "$BIN" --cfg "$OUT/$b.back.cfg" --export-save "$OUT/$b.2.txt"
    if cmp -s <(head -c 235 "$f") "$OUT/$b.back.cfg" && cmp -s "$OUT/$b.txt" "$OUT/$b.2.txt"; then
        n=$((n + 1))
    else
        bad "$b: export/import does not round-trip"
    fi
done
ok "$n cfg files round-trip (binary -> text -> binary, byte for byte)"
grep -q "^name_tail *= 76 69 63 68 20" "$OUT/tail.txt" && ok "bytes after a name are kept (name_tail)" || bad "tail: no name_tail"

# a hand edit: rename the pilot of slot 1, give him a rank
sed -e '/^\[pilot1\]/,/^\[pilot2\]/{s/^name *= .*/name = "Hand \\"Edited\\""/;s/^rank  *= [0-9]*/rank = 3/}' \
    "$OUT/flown.txt" > "$OUT/edit.txt"
"$BIN" --cfg "$OUT/edit.cfg" --import-save "$OUT/edit.txt"
"$BIN" --cfg "$OUT/edit.cfg" --export-save - > "$OUT/edit2.txt"
if grep -q '^name *= "Hand \\"Edited\\""' "$OUT/edit2.txt" && grep -q '^rank *= 3' "$OUT/edit2.txt" &&
   [ "$(head -c 23 "$OUT/edit.cfg" | tail -c 11)" = 'Hand "Edite' ]; then
    ok "a hand-edited text imports (name, rank)"
else
    bad "hand edit not imported"
fi
sed 's/^total_score .*/total_score = lots/' "$OUT/flown.txt" > "$OUT/broken.txt"
if "$BIN" --cfg "$OUT/broken.cfg" --import-save "$OUT/broken.txt" 2>"$OUT/err.txt"; then
    bad "a broken text was accepted"
elif [ -e "$OUT/broken.cfg" ]; then bad "a broken text wrote a cfg"
else ok "a broken text is refused ($(head -1 "$OUT/err.txt"))"; fi

# [save] text_copy: the game writes su25.cfg.txt next to the cfg when it saves
printf '[save]\ntext_copy = true\n' > "$OUT/s.ini"
printf '800 key CtrlQ\n' > "$OUT/q.txt"
"$BIN" --data "$ROOT/su25" --screen frontend --headless --settings "$OUT/s.ini" --cfg "$OUT/copy.cfg" --picks "$P" \
    --keys "$K9" --flight "$OUT/q.txt" --shot "$OUT/q.ppm" >/dev/null 2>&1
"$BIN" --cfg "$OUT/copy.cfg" --export-save "$OUT/copy.want.txt"
if [ -f "$OUT/copy.cfg.txt" ] && cmp -s "$OUT/copy.cfg.txt" "$OUT/copy.want.txt"; then
    ok "text_copy = true writes su25.cfg.txt on save"
else
    bad "text_copy: no or wrong su25.cfg.txt"
fi
game plain "800 key CtrlQ\n"
[ -e "$OUT/plain.cfg.txt" ] && bad "a .txt was written without text_copy" || ok "no .txt by default"
exit $fail
