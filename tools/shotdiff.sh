#!/usr/bin/env bash
# Compare a reference capture (DOSBox) against a new-engine frame and post to agent-stage.
#   tools/shotdiff.sh REF.png NEW.(png|ppm) "title"
# Prints the number of differing pixels (4% fuzz absorbs VGA 6-bit DAC rounding).
set -euo pipefail
ref="$1"; new="$2"; title="${3:-shot diff}"
out="$(dirname "$new")/$(basename "${new%.*}")_cmp.png"
tmp="$(mktemp --suffix .png)"; dif="$(mktemp --suffix .png)"
convert "$new" "$tmp"
n=$(compare -fuzz 4% -metric AE "$ref" "$tmp" "$dif" 2>&1 || true)
montage -label 'original (DOSBox)' "$ref" -label 'new engine' "$tmp" -label "diff: $n px" "$dif" \
  -tile 3x1 -geometry +4+4 -scale 200% "$out"
stage show --title "$title ($n px differ)" --file "$out" >/dev/null 2>&1 || true
rm -f "$tmp" "$dif"
echo "$n"
