#!/usr/bin/env bash
# Build the Windows XP SP3 base image (build/vm/xp/xp.qcow2) unattended and
# headless from the retail SP3 CD plus a WINNT.SIF floppy.
#
#   tools/vm/xp-install.sh [prepare|boot|finalize|all]
#   KEY_INDEX=2 tools/vm/xp-install.sh all     # use line 2 of build/vm/xp/keys.txt
# 'all' also runs xp-add-sb16.sh (installs the in-box SB16 WDM driver).
#
# prepare : blank 4 GB qcow2, floppy with WINNT.SIF (product key from
#           build/vm/xp/keys.txt), XPSETUP.CMD, XPTWEAK.REG and C:\STURM files
# boot    : CD boot (once), text + GUI setup, first logon runs A:\XPSETUP.CMD
#           (copies C:\STURM, sets autologon/Run key/quiet UI) and powers off
# finalize: compact to build/vm/xp/xp.qcow2 (read-only) and pin the VM clock
#           (build/vm/xp/rtc-base) so activation grace never expires
set -euo pipefail
VM_OS=xp
. "$(dirname "$0")/win98-lib.sh"

ISO="${XP_ISO:-$HOME/Downloads/en_windows_xp_professional_with_service_pack_3_x86_cd_x14-80428.iso}"
XPD="$VM_DIR/xp"
RAW="$XPD/xp-install.qcow2"
FLOPPY="$XPD/sif-floppy.img"
SHOTS="$XPD/install-shots"
KEYFILE="$XPD/keys.txt"
GUEST_SRC="$VM_TOOLS/guest"
GUEST_BIN="$VM_DIR/guest"

prepare() {
  [ -s "$KEYFILE" ] || { echo "missing $KEYFILE (one product key per line)"; exit 1; }
  mkdir -p "$XPD" "$SHOTS"
  make -s -C "$GUEST_SRC" OUT="$GUEST_BIN"
  local key; key="$(sed -n "${KEY_INDEX:-1}p" "$KEYFILE" | tr -d '\r\n ')"
  [ -n "$key" ] || { echo "no key on line ${KEY_INDEX:-1} of $KEYFILE"; exit 1; }
  rm -f "$RAW" "$FLOPPY"
  qemu-img create -q -f qcow2 "$RAW" 4G
  mkfs.fat -C -n XPSIF "$FLOPPY" 1440 >/dev/null
  local F="-i $FLOPPY"
  (umask 077; sed "s/@PRODUCT_KEY@/$key/" "$GUEST_SRC/xp/winnt.sif.in" > "$XPD/WINNT.SIF")
  mcopy $F "$XPD/WINNT.SIF" ::WINNT.SIF
  mcopy $F "$GUEST_SRC/xp/XPSETUP.CMD" ::XPSETUP.CMD
  mcopy $F "$GUEST_SRC/xp/XPTWEAK.REG" ::XPTWEAK.REG
  mmd $F ::STURM
  mcopy $F "$GUEST_SRC/xp/AUTORUN.CMD" ::STURM/AUTORUN.CMD
  mcopy $F "$GUEST_BIN/findrun.exe" ::STURM/FINDRUN.EXE
  mcopy $F "$GUEST_BIN/hello98.exe" ::STURM/HELLO98.EXE
  mcopy $F "$GUEST_BIN/ddtest.exe" ::STURM/DDTEST.EXE
  echo "prepared $RAW and $FLOPPY (key line ${KEY_INDEX:-1})"
}

boot() {
  local mon="$XPD/mon.sock" ser="$XPD/serial.log" pidf="$XPD/qemu.pid"
  rm -f "$mon" "$pidf"
  win98_qemu_args "$mon" "$ser" "$pidf"
  local fd=(-drive "file=$FLOPPY,format=raw,if=floppy,index=0"
            -drive "file=$ISO,format=raw,if=ide,index=2,media=cdrom,readonly=on"
            -boot order=c,once=d)
  [ -n "${RESUME:-}" ] && fd=("${fd[@]:0:4}" -boot c)
  echo "install started $(date +%T)"
  "$QEMU" "${QARGS[@]}" -drive "file=$RAW,format=qcow2,if=ide,index=0,media=disk" \
    "${fd[@]}" -daemonize
  local pid; pid="$(cat "$pidf")"
  echo "QEMU pid $pid ($VM_ACCEL), monitor $mon"
  local t=0 n=0 period="${SHOT_PERIOD:-15}" maxt="${INSTALL_TIMEOUT:-5400}" f last=""
  while kill -0 "$pid" 2>/dev/null; do
    sleep "$period"; t=$((t + period))
    f="$(printf '%s/%05d.png' "$SHOTS" "$t")"
    win98_shot "$mon" "$f" || true
    if [ -s "$f" ]; then
      n=$((n + 1)); last="$f"
      [ $((n % ${STAGE_EVERY:-12})) -eq 0 ] && stage show --title "xp install t=${t}s" --kind image --file "$f" >/dev/null 2>&1 || true
    fi
    if [ -z "${prov_at:-}" ] && grep -q '@@STURM xpsetup done' "$ser" 2>/dev/null; then
      prov_at=$t; echo "first logon provisioning done at ${t}s; waiting for power-off"
      stage show --title "xp install: first logon done" --kind image --file "$f" >/dev/null 2>&1 || true
    fi
    if [ -n "${prov_at:-}" ] && [ $((t - prov_at)) -ge 180 ]; then
      echo "no power-off after provisioning; quitting QEMU"; win98_stop "$mon" "$pidf"; break
    fi
    [ "$t" -ge "$maxt" ] && { echo "install timeout"; win98_stop "$mon" "$pidf"; return 1; }
  done
  echo "QEMU exited after ~${t}s; last shot $last"
  [ -n "${prov_at:-}" ] || { echo "provisioning marker not seen; check $SHOTS"; return 1; }
}

finalize() {
  local base="$XPD/xp.qcow2"
  [ -f "$base" ] && chmod u+w "$base"
  qemu-img convert -O qcow2 "$RAW" "$base"
  chmod a-w "$base"
  date +%Y-%m-%dT%H:%M:%S > "$XPD/rtc-base"
  qemu-img info "$base" | head -4
  echo "rtc pinned to $(cat "$XPD/rtc-base")"
}

case "${1:-all}" in
  prepare) prepare ;;
  boot) boot ;;
  finalize) finalize ;;
  all) prepare; boot; finalize; "$VM_TOOLS/xp-add-sb16.sh" ;;
  *) echo "usage: $0 [prepare|boot|finalize|all]"; exit 2 ;;
esac
