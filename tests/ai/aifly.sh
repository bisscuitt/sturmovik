#!/usr/bin/env bash
# Headless flights with the AI running (no emulator needed):
#   sams    RECON 1991 (p-series picks), the player parked next to the SAM/AAA sites west of the base:
#           the sites find the player, lock on (RWR lamps) and launch (SU_WPN_TRACE "launch def 1462")
#   convoy  CONVOY 1991: the scripted trucks drive off one after the other (+0x0c/0x14/0x28 s), the
#           airfields' aircraft and helicopters take off (state 0xa) and patrol (state 6)
# Prints "name ok|FAIL ..."; exit 1 on a failure.     BIN=path/to/sturmovik (default build/cmake/sturmovik)
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BIN="${BIN:-$ROOT/build/cmake/sturmovik}"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
Z="0,0,0,0,0,0,0,0,0,0,0,0"
P="5,0,1,20,0,2,6,1,$Z,0,0,0,15"
fail=0

fly() { # keys flightfile -> log
    rm -f "$OUT/t.cfg"
    SU_WPN_TRACE=1 SU_AI_TRACE=100 "$BIN" --data "$ROOT/su25" --screen frontend --headless --cfg "$OUT/t.cfg" \
        --picks "$P" --keys "$1" --flight "$2" --shot "$OUT/end.ppm" 2>&1
}

printf '1 place -184367 14089 0\n5 key 5\n430 stick 0 70\n470 stick 0 0\n650 key g\n2000 end\n' > "$OUT/sams.txt"
log=$(fly "Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter,Enter" "$OUT/sams.txt")
n=$(grep -c "launch def 1462 from" <<<"$log")
locked=$(grep -c "kind 4 st 01 eng 2" <<<"$log")
if [[ $n -ge 3 && $locked -ge 3 ]]; then echo "sams ok ($n launches)"; else echo "sams FAIL: $n launches, $locked locked"; fail=1; fi

printf '0 key 5\n430 stick 0 70\n470 stick 0 0\n650 key g\n3000 end\n' > "$OUT/convoy.txt"
D=$(printf 'Down,%.0s' $(seq 6))
log=$(fly "Enter,Enter,Enter,Enter,${D}Enter,Enter,Enter,Enter,Enter" "$OUT/convoy.txt")
if ! grep -q "ai: mission convoy.s" <<<"$log"; then
    echo "convoy FAIL: $(grep 'ai: mission' <<<"$log")"; fail=1
else
    trucks=$(grep -E "^ai: f 3000 obj [0-9]+ cls 1d5c kind 2 st 02 .* spd 80" <<<"$log" | wc -l)
    patrol=$(grep -E "^ai: f 3000 obj [0-9]+ cls [0-9a-f]+ kind [01] st 06" <<<"$log" | wc -l)
    if [[ $trucks -ge 3 && $patrol -ge 10 ]]; then echo "convoy ok ($trucks trucks driving, $patrol aircraft on patrol)"
    else echo "convoy FAIL: $trucks trucks, $patrol patrolling"; fail=1; fi
fi
exit $fail
