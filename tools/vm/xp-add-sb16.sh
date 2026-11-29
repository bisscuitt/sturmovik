#!/usr/bin/env bash
# Install XP's in-box "Sound Blaster 16 or AWE32 or compatible (WDM)" driver
# into build/vm/xp/xp.qcow2. XP Setup does not detect the (non-PnP ISA) QEMU
# sb16, so this drives the Add Hardware wizard with keystrokes in a --commit
# run. Run once after xp-install.sh. Screenshots: build/vm/xpsb16/w*.png
set -euo pipefail
. "$(dirname "$0")/win98-lib.sh"
T="$VM_DIR/xpsb16"; mkdir -p "$T"
printf '%s\r\n' '@echo off' 'echo waiting for host > COM1' 'pause' > "$T/run.bat"
rm -f "$T/out/serial.log"
"$VM_TOOLS/xp-run.sh" --commit --stage-every 0 --shot-every 0 "$T" 900 > "$T/run.log" 2>&1 &
RPID=$!
until grep -q 'waiting for host' "$T/out/serial.log" 2>/dev/null; do
  sleep 2; kill -0 "$RPID" 2>/dev/null || { cat "$T/run.log"; exit 1; }
done
K="$VM_TOOLS/win98-sendkey.sh"; S="$VM_TOOLS/win98-shot.sh"
sleep 3
$K meta_l-r wait:2 text:hdwwiz.cpl ret wait:4 ret wait:15; $S "$T/w1.png"   # welcome -> "connected?"
$K alt-y wait:1 alt-n wait:4 end wait:1 alt-n wait:4; $S "$T/w2.png"       # "Add a new hardware device"
$K alt-n wait:40; $S "$T/w3.png"                                          # automatic search (finds nothing)
$K alt-n wait:4 text:Sound wait:1; $S "$T/w4.png"                         # type list
$K alt-n wait:8 text:Creative wait:2; $S "$T/w5.png"                      # manufacturer
$K tab wait:1 s wait:1 alt-n wait:4; $S "$T/w6.png"                       # model: Sound Blaster 16
$K alt-n wait:20; $S "$T/w7.png"                                          # install
$K ret wait:5; $S "$T/w8.png"                                             # finish
$K spc                                                                    # release RUN.BAT -> shutdown -> commit
wait "$RPID" || true
grep -E 'commit|status' "$T/run.log"
