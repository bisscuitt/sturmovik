#!/usr/bin/env bash
# Take a screenshot of the running win98-run.sh VM right now.
#   tools/vm/win98-shot.sh [OUT.png]      (default: build/vm/runs/current/shot-<time>.png)
#   add --stage to also post it to the stage
set -euo pipefail
. "$(dirname "$0")/win98-lib.sh"
MON="${WIN98_MON:-$VM_DIR/runs/current/mon.sock}"
[ -S "$MON" ] || { echo "no running VM monitor at $MON" >&2; exit 1; }
post=0; out=""
for a in "$@"; do [ "$a" = --stage ] && post=1 || out="$a"; done
out="${out:-$VM_DIR/runs/current/shot-$(date +%H%M%S).png}"
$QMON "$MON" shot "$out"
[ "$post" = 1 ] && stage show --title "win98 $(basename "$out")" --kind image --file "$out" >/dev/null 2>&1 || true
