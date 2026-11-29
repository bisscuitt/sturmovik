#!/usr/bin/env bash
# Build the Win98 SE base image (build/vm/win98.qcow2) unattended and headless.
#
#   tools/vm/win98-install.sh [prepare|provision|boot|finalize|all]
#   RESUME=1 tools/vm/win98-install.sh boot    # continue an interrupted install
#
# Takes ~45 min under TCG. Setup still shows its first-boot wizard pages
# despite msbatch.inf; the boot loop recognises them and presses alt-a/Enter.
#
# prepare : raw 2 GB disk, FAT32 C: (sector 63), Win98 CABs copied to C:\WIN98,
#           msbatch.inf with the product key from build/vm/product.key,
#           C:\STURM helpers, and a DOS boot floppy whose AUTOEXEC runs Setup.
# boot    : run QEMU (floppy once, then disk) until Setup has finished and
#           Windows reaches the desktop; screenshots go to build/vm/install-shots
#           and are posted to the stage. Ends with a clean guest power-off.
# provision: refresh C:\STURM (autorun harness + helper exes) offline.
# finalize: convert the raw disk to build/vm/win98.qcow2 (the pristine base).
set -euo pipefail
. "$(dirname "$0")/win98-lib.sh"

ISO="${WIN98_ISO:-$HOME/Downloads/Windows 98 Second Edition.iso}"
WORK="$VM_DIR/install"
SHOTS="$VM_DIR/install-shots"
FLOPPY="$WORK/setup-floppy.img"
KEYFILE="$VM_DIR/product.key"
GUEST_SRC="$VM_TOOLS/guest"
GUEST_BIN="$VM_DIR/guest"

crlf() { sed 's/\r*$/\r/'; }

prepare() {
  [ -s "$KEYFILE" ] || { echo "missing $KEYFILE (one line: the product key)"; exit 1; }
  mkdir -p "$WORK" "$SHOTS"
  if [ ! -d "$VM_DIR/iso98/win98" ]; then
    mkdir -p "$VM_DIR/iso98"
    (cd "$VM_DIR/iso98" && 7z x -y "$ISO" 'win98/*.*' '[BOOT]/*' >/dev/null)
  fi
  make -s -C "$GUEST_SRC" OUT="$GUEST_BIN"

  # --- system disk --------------------------------------------------------
  rm -f "$VM_RAW"
  truncate -s 2G "$VM_RAW"
  printf 'label: dos\nstart=63, type=c, bootable\n' | sfdisk -q "$VM_RAW"
  local secs=$(( $(stat -c %s "$VM_RAW") / 512 - 63 ))
  mkfs.fat -F 32 -n WIN98 -h 63 -g 128/63 --offset 63 "$VM_RAW" $((secs / 2)) >/dev/null
  local C="-i $VM_RAW@@$C_OFFSET"
  mmd $C ::/WIN98 ::/STURM
  mcopy $C -s -Q "$VM_DIR"/iso98/win98/* ::/WIN98/
  local key; key="$(head -n1 "$KEYFILE" | tr -d '\r\n ')"
  sed "s/@PRODUCT_KEY@/$key/" "$GUEST_SRC/msbatch.inf.in" | crlf > "$WORK/MSBATCH.INF"
  mcopy $C -o "$WORK/MSBATCH.INF" ::/WIN98/MSBATCH.INF
  provision

  # --- setup boot floppy (Win98 SE startup disk, menu replaced) ----------
  cp "$VM_DIR/iso98/[BOOT]/Boot-1.44M.img" "$FLOPPY"
  chmod u+w "$FLOPPY"
  printf '%s\n' 'device=a:\himem.sys /testmem:off' 'files=60' 'buffers=20' \
    'dos=high,umb' 'stacks=9,256' 'lastdrive=z' | crlf > "$WORK/CONFIG.SYS"
  printf '%s\n' '@echo off' 'set temp=c:\' 'set tmp=c:\' 'path=a:\;c:\win98' \
    'c:\win98\smartdrv.exe' 'c:' 'cd \win98' \
    'setup.exe c:\win98\msbatch.inf /is /iq /im /nm /ie /iv' | crlf > "$WORK/AUTOEXEC.BAT"
  mcopy -i "$FLOPPY" -o "$WORK/CONFIG.SYS" ::CONFIG.SYS
  mcopy -i "$FLOPPY" -o "$WORK/AUTOEXEC.BAT" ::AUTOEXEC.BAT
  # JO.SYS is the CD "boot from hard disk / CD-ROM" chooser (defaults to HD)
  mdel -i "$FLOPPY" ::JO.SYS
  echo "prepared $VM_RAW and $FLOPPY"
}

# (Re)copy the C:\STURM test harness into the raw install disk (offline).
provision() {
  make -s -C "$GUEST_SRC" OUT="$GUEST_BIN"
  local C="-i $VM_RAW@@$C_OFFSET"
  mmd $C ::/STURM 2>/dev/null || true
  mcopy $C -o "$GUEST_SRC/AUTORUN.BAT" ::/STURM/AUTORUN.BAT
  mcopy $C -o "$GUEST_BIN/findrun.exe" ::/STURM/FINDRUN.EXE
  mcopy $C -o "$GUEST_BIN/w98shut.exe" ::/STURM/W98SHUT.EXE
  mcopy $C -o "$GUEST_BIN/hello98.exe" ::/STURM/HELLO98.EXE
  mcopy $C -o "$GUEST_BIN/ddtest.exe" ::/STURM/DDTEST.EXE
  # once Setup has written MSDOS.SYS: no ScanDisk prompt after a hard stop
  if mcopy $C ::/MSDOS.SYS "$WORK/MSDOS.SYS.cur" 2>/dev/null && grep -q '^AutoScan=1' "$WORK/MSDOS.SYS.cur"; then
    sed 's/^AutoScan=1\r$/AutoScan=0\r\nBootDelay=0\r/' "$WORK/MSDOS.SYS.cur" > "$WORK/MSDOS.SYS.new"
    mattrib $C -r -s -h ::/MSDOS.SYS
    mcopy $C -o "$WORK/MSDOS.SYS.new" ::/MSDOS.SYS
    mattrib $C +r +s +h ::/MSDOS.SYS
  fi
}

boot() {
  local mon="$WORK/mon.sock" ser="$WORK/serial.log" pidf="$WORK/qemu.pid"
  rm -f "$mon" "$pidf"
  win98_qemu_args "$mon" "$ser" "$pidf"
  # RESUME=1 continues an interrupted install from the hard disk only.
  local fd=(-drive "file=$FLOPPY,format=raw,if=floppy,index=0,readonly=on" -boot order=ac,menu=off)
  [ -n "${RESUME:-}" ] && { fd=(-boot c); ejected=1; }
  "$QEMU" "${QARGS[@]}" \
    -drive "file=$VM_RAW,format=raw,if=ide,index=0,media=disk,cache=writeback" \
    "${fd[@]}" -daemonize
  local pid; pid="$(cat "$pidf")"
  echo "QEMU pid $pid, monitor $mon"
  local t=0 n=0 last="" period="${SHOT_PERIOD:-20}" maxt="${INSTALL_TIMEOUT:-5400}"
  while kill -0 "$pid" 2>/dev/null; do
    sleep "$period"; t=$((t + period))
    local f; f="$(printf '%s/%05d.png' "$SHOTS" "$t")"
    win98_shot "$mon" "$f" || true
    if [ -s "$f" ]; then
      n=$((n + 1)); last="$f"
      # Even with msbatch.inf, SE's first-boot wizard shows User Info, EULA,
      # Product Key (prefilled) and Start Wizard pages. Detect the wizard
      # (full blue desktop + grey dialog) and press alt-a (accept) + Enter.
      if [ "$t" -ge "${wiz_next:-0}" ] && python3 -I -c 'import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
ok = im.size == (640, 480) and im.getpixel((5, 5)) == (0, 0, 255) == im.getpixel((620, 470)) \
     and im.getpixel((300, 410)) == (192, 199, 200)
sys.exit(0 if ok else 1)' "$f" 2>/dev/null; then
        echo "setup wizard page at ${t}s: alt-a + Enter"
        $QMON "$mon" keys alt-a sleep:1 ret >/dev/null 2>&1 || true
        wiz_next=$((t + 40))   # TCG is slow to switch pages; don't spam Enter
      fi
      [ $((n % ${STAGE_EVERY:-6})) -eq 0 ] && stage show --title "win98 install t=${t}s" --kind image --file "$f" >/dev/null 2>&1 || true
    fi
    # Setup copies itself to C: within a minute; drop the floppy so later
    # reboots come up from the hard disk.
    if [ "$t" -ge "${FLOPPY_EJECT:-120}" ] && [ -z "${ejected:-}" ]; then
      $QMON "$mon" cmd "eject -f floppy0" >/dev/null 2>&1 || true; ejected=1; echo "floppy ejected at ${t}s"
    fi
    # C:\STURM\AUTORUN.BAT (Run key) reports on COM1 once the desktop is up:
    # let first-logon tasks settle, then shut down through the Start menu.
    if [ -z "${shut_at:-}" ] && grep -q '@@STURM' "$ser" 2>/dev/null; then
      [ -z "${desk_at:-}" ] && { desk_at=$t; echo "desktop reached at ${t}s"; \
        stage show --title "win98 install: desktop reached" --kind image --file "$f" >/dev/null 2>&1 || true; }
      if [ $((t - desk_at)) -ge "${SETTLE:-90}" ]; then
        echo "shutting down at ${t}s"; shut_at=$t
        $QMON "$mon" keys ctrl-esc sleep:2 u sleep:3 ret >/dev/null 2>&1 || true
      fi
    fi
    if [ -n "${shut_at:-}" ] && [ $((t - shut_at)) -ge 180 ]; then
      echo "no power-off after shutdown request; quitting QEMU"; win98_stop "$mon" "$pidf"; break
    fi
    [ "$t" -ge "$maxt" ] && { echo "install timeout"; win98_stop "$mon" "$pidf"; return 1; }
  done
  echo "QEMU exited after ~${t}s; last shot $last"
}

finalize() {
  qemu-img convert -O qcow2 "$VM_RAW" "$VM_BASE"
  qemu-img info "$VM_BASE" | head -5
}

case "${1:-all}" in
  prepare) prepare ;;
  provision) provision ;;
  boot) boot ;;
  finalize) finalize ;;
  all) prepare; boot; provision; finalize ;;
  *) echo "usage: $0 [prepare|provision|boot|finalize|all]"; exit 2 ;;
esac
