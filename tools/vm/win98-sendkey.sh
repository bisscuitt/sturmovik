#!/usr/bin/env bash
# Send keys (or any monitor command) to the running win98-run.sh VM.
#
#   tools/vm/win98-sendkey.sh ret                    # press Enter
#   tools/vm/win98-sendkey.sh down down ret wait:2 esc
#   tools/vm/win98-sendkey.sh text:hello spc text:world
#   tools/vm/win98-sendkey.sh --cmd "mouse_move 20 0"    # raw HMP command
#   WIN98_MON=/path/mon.sock tools/vm/win98-sendkey.sh ...  # another VM
#
# Key names are QEMU's: ret esc spc tab up down left right f1..f12 alt-f4
# ctrl-alt-delete shift-a a..z 0..9 minus equal comma dot slash ...
set -euo pipefail
. "$(dirname "$0")/win98-lib.sh"
MON="${WIN98_MON:-$VM_DIR/runs/current/mon.sock}"
[ -S "$MON" ] || { echo "no running VM monitor at $MON" >&2; exit 1; }
if [ "${1:-}" = --cmd ]; then shift; exec $QMON "$MON" cmd "$*"; fi
for tok in "$@"; do
  case "$tok" in
    wait:*|sleep:*) sleep "${tok#*:}" ;;
    *) $QMON "$MON" keys "$tok" ;;
  esac
done
