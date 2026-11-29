#!/usr/bin/env bash
# Regenerate build/vm/exports/{win98se,xpsp3}/<dll>.txt (export names, one per
# line, byte-sorted) from the Win98 SE and XP SP3 install CDs.
#   tools/vm/win98-exports.sh
set -euo pipefail
. "$(dirname "$0")/win98-lib.sh"
W98_ISO="${WIN98_ISO:-$HOME/Downloads/Windows 98 Second Edition.iso}"
XP_ISO="${XP_ISO:-$HOME/Downloads/en_windows_xp_professional_with_service_pack_3_x86_cd_x14-80428.iso}"
DLLS="kernel32 user32 gdi32 advapi32 msvcrt winmm ddraw dinput dsound shell32 ole32 comdlg32"
PEX="python3 -I $VM_TOOLS/pe_exports.py"

mkdir -p "$VM_DIR/dll98" "$VM_DIR/xpsp3" "$VM_DIR/exports/win98se" "$VM_DIR/exports/xpsp3"
if [ ! -d "$VM_DIR/iso98/win98" ]; then
  (cd "$VM_DIR/iso98" 2>/dev/null || { mkdir -p "$VM_DIR/iso98"; cd "$VM_DIR/iso98"; }
   7z x -y "$W98_ISO" 'win98/*.*' >/dev/null)
fi
# The Win98 CABs form one spanning set; -F from the first cab finds each file once.
for d in $DLLS; do
  [ -f "$VM_DIR/dll98/$d.dll" ] || cabextract -q -L -d "$VM_DIR/dll98" -F "$d.dll" "$VM_DIR/iso98/win98/BASE4.CAB"
  if [ ! -f "$VM_DIR/xpsp3/$d.dll" ]; then
    up="$(echo "$d" | tr a-z A-Z)"
    (cd "$VM_DIR/xpsp3" && 7z e -y "$XP_ISO" "I386/$up.DL_" >/dev/null && cabextract -q -L "$up.DL_")
  fi
done
{
  echo "# export lists (names only). Source: Win98 SE CD (BASE4.CAB set), XP SP3 CD (I386/*.DL_)"
  printf '%-9s %-16s %5s   %-16s %5s\n' dll win98se n xpsp3 n
  for d in $DLLS; do
    $PEX "$VM_DIR/dll98/$d.dll" > "$VM_DIR/exports/win98se/$d.txt"
    $PEX "$VM_DIR/xpsp3/$d.dll" > "$VM_DIR/exports/xpsp3/$d.txt"
    printf '%-9s %-16s %5d   %-16s %5d\n' "$d" \
      "$($PEX --version "$VM_DIR/dll98/$d.dll")" "$(wc -l < "$VM_DIR/exports/win98se/$d.txt")" \
      "$($PEX --version "$VM_DIR/xpsp3/$d.dll")" "$(wc -l < "$VM_DIR/exports/xpsp3/$d.txt")"
  done
} | tee "$VM_DIR/exports/VERSIONS.txt"
