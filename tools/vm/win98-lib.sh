# shellcheck shell=bash
# Shared settings for the headless Win98 SE / XP SP3 test VMs. Sourced by
# win98-*.sh, xp-*.sh and vm-run.sh. VM_OS (win98|xp) picks the profile.
#
# Hard rules: no window (-display none), no sound (audiodev none for every
# sound device incl. the PC speaker), monitor on a unix socket only.

VM_ROOT="${VM_ROOT:-$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)}"
VM_DIR="${VM_DIR:-$VM_ROOT/build/vm}"
VM_TOOLS="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
VM_OS="${VM_OS:-win98}"
VM_RAW="${VM_RAW:-$VM_DIR/win98-install.img}"  # raw disk used during install
QEMU="${QEMU:-qemu-system-i386}"
# A volume Windows still had mounted (hard stop) has its FAT "dirty" bit set;
# without this mtools refuses it with "Error reading FAT".
export MTOOLS_SKIP_CHECK=1
QMON="python3 -I $VM_TOOLS/qmon.py"

# Accelerator / CPU per OS (call vm_select_os after changing VM_OS).
# Win98: TCG. Under KVM on this Zen 3 host Win98 hits the known 9x
#   TLB-invalidation bug (random "missing export" errors, Explorer crashes).
#   No local APIC: with one, a Win98 boot stage hangs waiting for the BIOS
#   tick because PIC interrupts never reach the CPU.
# XP: KVM is fine. The RTC is pinned to the install date (build/vm/xp/rtc-base)
#   so the 30-day activation grace period never runs out.
vm_select_os() {
  VM_OS="$1"
  case "$VM_OS" in
    win98)
      VM_BASE="${VM_BASE:-$VM_DIR/win98.qcow2}"
      VM_ACCEL="${WIN98_ACCEL:-tcg}"; VM_CPU="${WIN98_CPU:-pentium3,-apic}"
      VM_MEM="${WIN98_MEM:-256}"; VM_RTC=localtime ;;
    xp)
      VM_BASE="${VM_BASE:-$VM_DIR/xp/xp.qcow2}"
      VM_ACCEL="${XP_ACCEL:-kvm}"; VM_CPU="${XP_CPU:-qemu32}"
      VM_MEM="${XP_MEM:-512}"
      VM_RTC="$(cat "$VM_DIR/xp/rtc-base" 2>/dev/null || echo localtime)" ;;
    *) echo "unknown VM_OS $VM_OS (win98|xp)" >&2; return 1 ;;
  esac
}
vm_select_os "$VM_OS"

# Partition offset of C: inside the raw image (sector 63, classic DOS layout).
C_OFFSET=$((63 * 512))

# win98_qemu_args MON_SOCK SERIAL_OUT PIDFILE -> fills array QARGS
win98_qemu_args() {
  local mon="$1" serial="$2" pid="$3"
  QARGS=(
    -name "$VM_OS-test"
    -machine "pc,accel=$VM_ACCEL,pcspk-audiodev=snd0"
    -cpu "$VM_CPU" -smp 1 -m "$VM_MEM"
    -rtc "base=$VM_RTC"
    -vga cirrus
    -display none
    -audiodev none,id=snd0
    -device sb16,audiodev=snd0
    -device adlib,audiodev=snd0
    -nic none
    -monitor "unix:$mon,server,nowait"
    -serial "file:$serial"
    -pidfile "$pid"
  )
}

# Convert screendump to PNG via the monitor.
win98_shot() { $QMON "$1" shot "$2" >/dev/null 2>&1; }

# Wait for a pidfile process to exit (max N seconds). 0 = exited.
win98_wait_pid() {
  local pid="$1" max="$2" i=0
  while kill -0 "$pid" 2>/dev/null; do
    sleep 1; i=$((i + 1))
    [ "$i" -ge "$max" ] && return 1
  done
  return 0
}

# Stop QEMU: monitor quit, then SIGTERM/SIGKILL by PID (never pkill -f).
win98_stop() {
  local mon="$1" pidfile="$2" pid
  pid="$(cat "$pidfile" 2>/dev/null || true)"
  [ -S "$mon" ] && $QMON "$mon" quit >/dev/null 2>&1 || true
  if [ -n "$pid" ] && kill -0 "$pid" 2>/dev/null; then
    win98_wait_pid "$pid" 5 || { kill "$pid" 2>/dev/null; win98_wait_pid "$pid" 5 || kill -9 "$pid" 2>/dev/null; }
  fi
}
