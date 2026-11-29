#!/usr/bin/env bash
# Run a Windows program inside a headless test VM (Win98 SE or XP SP3).
#
#   tools/vm/vm-run.sh --os win98|xp [options] <host_dir> [timeout_s]
#   tools/vm/win98-run.sh [options] <host_dir> [timeout_s]   (= --os win98)
#   tools/vm/xp-run.sh    [options] <host_dir> [timeout_s]   (= --os xp)
#
# <host_dir> must contain RUN.BAT (plus whatever it needs, e.g. sturmovik.exe
# and su25\). Its contents are copied onto a fresh FAT16 hard disk that the VM
# sees as its first free hard-disk letter (D: on Win98, E: on XP where the
# CD-ROM took D:). At logon C:\STURM\AUTORUN.BAT (Win98) / AUTORUN.CMD (XP)
# finds the drive with RUN.BAT, runs it with that drive as working dir, then
# powers Windows off. Everything on D: afterwards (logs, files the program
# wrote) is copied back to <out>/drive/.
#
# Notes for RUN.BAT authors (Win98 COMMAND.COM / XP CMD.EXE):
#   * GUI exes return immediately from a batch file; use  START /W prog.exe
#   * don't hard-code D:\ - use relative paths (cwd is the test drive root)
#   * 'echo text > COM1' (or 'type file > COM1') streams to <out>/serial.log live
#   * create D:\NOSHUT.TXT to keep Windows running after RUN.BAT ends
#
# Options:
#   --out DIR          output dir (default <host_dir>/out)
#   --shot-every N     screendump period in seconds (default 5; 0 = off)
#   --keys "SPEC"      key script, started when RUN.BAT starts. Tokens:
#                        wait:S          sleep S seconds (fractions ok)
#                        <qemu key>      e.g. ret esc up down left right spc
#                                        f1 alt-f4 ctrl-alt-delete shift-a
#                        text:abc        type a string (no spaces; use spc)
#                        shot            take an extra screenshot now
#   --stage-every K    post every K-th screenshot to the stage (default 6; 0 off)
#   --size MB          size of the D: disk (default: auto)
#   --os win98|xp      which VM (default win98)
#   --accel kvm|tcg    (default: win98 tcg, xp kvm)
#   --keep             keep the run work dir (overlay disk etc.)
#   --base IMG         base image (default build/vm/win98.qcow2 / xp/xp.qcow2)
#   --commit           after a clean run (status ok), merge the run's system
#                      disk changes into the base image (for base tweaks:
#                      installing drivers/runtimes, registry changes)
#
# While a run is going, tools/vm/win98-sendkey.sh and tools/vm/win98-shot.sh
# talk to it through build/vm/runs/current/mon.sock.
set -euo pipefail
. "$(dirname "$0")/win98-lib.sh"

OUT="" SHOT_EVERY=5 KEYS="" STAGE_EVERY=6 SIZE_MB="" KEEP=0 COMMIT=0
OS="${VM_RUN_OS:-win98}" ACCEL_OPT="" BASE_OPT=""
while [ $# -gt 0 ]; do
  case "$1" in
    --out) OUT="$2"; shift 2 ;;
    --shot-every) SHOT_EVERY="$2"; shift 2 ;;
    --keys) KEYS="$2"; shift 2 ;;
    --stage-every) STAGE_EVERY="$2"; shift 2 ;;
    --size) SIZE_MB="$2"; shift 2 ;;
    --accel) ACCEL_OPT="$2"; shift 2 ;;
    --os) OS="$2"; shift 2 ;;
    --keep) KEEP=1; shift ;;
    --commit) COMMIT=1; shift ;;
    --base) BASE_OPT="$2"; shift 2 ;;
    -h|--help) sed -n '2,46p' "$0"; exit 0 ;;
    --) shift; break ;;
    -*) echo "unknown option $1" >&2; exit 2 ;;
    *) break ;;
  esac
done
[ $# -ge 1 ] || { sed -n '2,46p' "$0"; exit 2; }
VM_BASE="$BASE_OPT"; vm_select_os "$OS"
[ -n "$ACCEL_OPT" ] && VM_ACCEL="$ACCEL_OPT"
HOST_DIR="$(cd "$1" && pwd)"; TIMEOUT="${2:-300}"
OUT="${OUT:-$HOST_DIR/out}"; mkdir -p "$OUT"; OUT="$(cd "$OUT" && pwd)"
VM_BASE="$(readlink -f "$VM_BASE")"
[ -f "$VM_BASE" ] || { echo "no base image $VM_BASE (run tools/vm/$OS-install.sh)" >&2; exit 1; }
ls "$HOST_DIR" | grep -qi '^run\.bat$' || { echo "$HOST_DIR has no RUN.BAT" >&2; exit 1; }

STAMP="$(date +%Y%m%d-%H%M%S)-$$"
WORK="$VM_DIR/runs/$STAMP"
mkdir -p "$WORK" "$OUT/shots"
rm -f "$OUT"/shots/*.png "$OUT/serial.log"
ln -sfn "$WORK" "$VM_DIR/runs/current"
MON="$WORK/mon.sock" SER="$OUT/serial.log" PIDF="$WORK/qemu.pid"
DATA="$WORK/data.img" SYS="$WORK/system.qcow2"
log() { echo "[$OS-run $(date +%H:%M:%S)] $*"; }

# --- test drive D: (MBR + FAT16 at sector 63) -------------------------------
if [ -z "$SIZE_MB" ]; then
  used_kb=$(du -sk --exclude=out "$HOST_DIR" | cut -f1)
  SIZE_MB=$(( used_kb * 2 / 1024 + 64 ))
  [ "$SIZE_MB" -gt 2000 ] && SIZE_MB=2000
fi
truncate -s "${SIZE_MB}M" "$DATA"
printf 'label: dos\nstart=63, type=6\n' | sfdisk -q "$DATA"
secs=$(( SIZE_MB * 2048 - 63 ))
mkfs.fat -F 16 -n STURMTEST -h 63 --offset 63 "$DATA" $((secs / 2)) >/dev/null
D="$DATA@@$C_OFFSET"
(cd "$HOST_DIR" && for f in * .[!.]*; do
   [ -e "$f" ] || continue
   # never ship results back in: skip <host_dir>/out and the --out dir
   { [ "$f" = out ] || [ "$(cd "$f" 2>/dev/null && pwd)" = "$OUT" ]; } && continue
   mcopy -i "$D" -s -Q -o "$f" ::/
 done)
# normalise the batch name and line endings so COMMAND.COM is happy
rb="$(ls "$HOST_DIR" | grep -i '^run\.bat$' | head -1)"
sed 's/\r*$/\r/' "$HOST_DIR/$rb" > "$WORK/RUN.BAT"
mdel -i "$D" "::/$rb" 2>/dev/null || true
mcopy -i "$D" -o "$WORK/RUN.BAT" ::/RUN.BAT
log "test drive = ${SIZE_MB} MB FAT16 from $HOST_DIR"

# --- boot -------------------------------------------------------------------
qemu-img create -q -f qcow2 -F qcow2 -b "$VM_BASE" "$SYS"
win98_qemu_args "$MON" "$SER" "$PIDF"
: > "$SER"
"$QEMU" "${QARGS[@]}" -no-reboot \
  -drive "file=$SYS,format=qcow2,if=ide,index=0,media=disk" \
  -drive "file=$DATA,format=raw,if=ide,index=1,media=disk" \
  -boot c -daemonize
QPID="$(cat "$PIDF")"
log "QEMU pid $QPID ($OS, accel $VM_ACCEL), monitor $MON, timeout ${TIMEOUT}s"

cleanup() {
  win98_stop "$MON" "$PIDF" 2>/dev/null || true
  [ -n "${KPID:-}" ] && kill "$KPID" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

nshot=0
shot() { # shot [label]
  nshot=$((nshot + 1))
  local f; f="$(printf '%s/shots/%04d-%05ds%s.png' "$OUT" "$nshot" "$SECONDS" "${1:+-$1}")"
  win98_shot "$MON" "$f" || return 0
  [ -s "$f" ] || return 0
  LAST_SHOT="$f"
  if [ "${2:-}" = force ] || { [ "$STAGE_EVERY" -gt 0 ] && [ $((nshot % STAGE_EVERY)) -eq 0 ]; }; then
    stage show --title "$OS-run $(basename "$HOST_DIR") ${SECONDS}s${1:+ $1}" --kind image --file "$f" >/dev/null 2>&1 || true
  fi
}

# key script runner (background): starts when RUN.BAT starts
if [ -n "$KEYS" ]; then
  (
    until grep -q '@@STURM start' "$SER" 2>/dev/null; do sleep 0.5; kill -0 "$QPID" 2>/dev/null || exit 0; done
    for tok in $KEYS; do
      case "$tok" in
        wait:*|sleep:*) sleep "${tok#*:}" ;;
        shot) touch "$WORK/shot-now" ;;
        text:*) $QMON "$MON" keys "$tok" >/dev/null ;;
        *) $QMON "$MON" keys "$tok" >/dev/null ;;
      esac
    done
  ) & KPID=$!
fi

SECONDS=0; started=0; done_at=""; LAST_SHOT=""; next_shot=$SHOT_EVERY
while kill -0 "$QPID" 2>/dev/null; do
  sleep 1
  if [ "$started" = 0 ] && grep -q '@@STURM start' "$SER"; then
    started=1; log "RUN.BAT started at ${SECONDS}s"; shot runbat force
  fi
  if [ -z "$done_at" ] && grep -q '@@STURM done' "$SER"; then
    done_at=$SECONDS; log "RUN.BAT finished at ${SECONDS}s, waiting for power-off"; shot done force
  fi
  if [ -e "$WORK/shot-now" ]; then rm -f "$WORK/shot-now"; shot req force; fi
  if [ "$SHOT_EVERY" -gt 0 ] && [ "$SECONDS" -ge "$next_shot" ]; then
    shot; next_shot=$((SECONDS + SHOT_EVERY))
  fi
  if [ -n "$done_at" ] && [ $((SECONDS - done_at)) -ge 45 ]; then
    log "no power-off 45 s after RUN.BAT ended; stopping QEMU"; break
  fi
  if [ "$SECONDS" -ge "$TIMEOUT" ]; then
    log "timeout after ${TIMEOUT}s; stopping QEMU (files written since the last flush may be lost)"
    shot timeout force; break
  fi
done
cleanup; trap - EXIT INT TERM
if [ -n "$done_at" ]; then STATUS=ok; elif [ "$started" = 1 ]; then STATUS=timeout-in-runbat; else STATUS=timeout-before-runbat; fi

# --- collect ----------------------------------------------------------------
rm -rf "$OUT/drive"; mkdir -p "$OUT/drive"
mcopy -i "$D" -s -n -m "::/*" "$OUT/drive/" 2>/dev/null || true
[ -n "$LAST_SHOT" ] && cp "$LAST_SHOT" "$OUT/last.png"
echo "$STATUS" > "$OUT/status.txt"
if [ "$COMMIT" = 1 ]; then
  if [ "$STATUS" = ok ]; then
    chmod u+w "$VM_BASE"; qemu-img commit -q "$SYS"; chmod a-w "$VM_BASE"
    log "committed system disk changes into $VM_BASE"
  else
    log "NOT committing: run status $STATUS"
  fi
fi
[ "$KEEP" = 1 ] || rm -f "$SYS" "$DATA"
log "status: $STATUS"
log "results: $OUT/drive/  (test drive contents after the run)"
log "serial:  $OUT/serial.log   shots: $OUT/shots/ ($nshot)   last: $OUT/last.png"
[ "$STATUS" = ok ]
