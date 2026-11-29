#!/usr/bin/env bash
# Check that a Windows .exe imports only functions the target Windows has.
#
#   tools/check-imports.sh EXE win98se|xpsp3 [EXPORTS_DIR]   against the export lists of that
#        system's real DLLs: EXPORTS_DIR/<os>/<dll>.txt (or <dll-without-.dll>.txt), one export
#        name per line (default EXPORTS_DIR: build/vm/exports). The lists come from the
#        Windows install media and are not part of the repository.
#   tools/check-imports.sh EXE --allowlist FILE   against a list of "dll!function" lines (the
#        CI check: packaging/windows-classic/imports-allowed.txt holds the pairs proven present on
#        Windows 98 SE and XP SP3 with the first form)
#   tools/check-imports.sh EXE --list   print the imports as "dll!function" (dll lowercase), e.g.
#        to write that allowlist after both checks passed
#   --no-sse (with any form)   also fail if the code uses SSE / MMX registers (the classic build
#        targets a Pentium II with the x87; needs OBJDUMP, llvm-objdump or <triple>-objdump)
#
# Imports by ordinal are shown as dll!#N and must be listed as such. Delay-load imports count
# too. Exit status 0 = every import is present.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
usage() { sed -n '2,19p' "$0" | sed 's/^# \{0,1\}//'; exit 2; }
[ $# -ge 2 ] || usage
EXE="$1"; shift
no_sse=0 mode="" arg="" dir="$ROOT/build/vm/exports"
while [ $# -gt 0 ]; do
    case "$1" in
    --no-sse) no_sse=1 ;;
    --allowlist) mode=allow; arg="$2"; shift ;;
    --list) mode=list ;;
    -h|--help) usage ;;
    *) if [ -z "$mode" ]; then mode=os; arg="$1"; elif [ "$mode" = os ]; then dir="$1"; else usage; fi ;;
    esac
    shift
done
[ -n "$mode" ] || usage
[ -f "$EXE" ] || { echo "no such file: $EXE" >&2; exit 2; }

# the import table, parsed here (no dependency on an objdump's output format)
imports=$(python3 -I - "$EXE" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
pe = struct.unpack_from('<I', d, 0x3c)[0]
assert d[pe:pe + 4] == b'PE\0\0', 'not a PE file'
nsec, = struct.unpack_from('<H', d, pe + 6)
optsz, = struct.unpack_from('<H', d, pe + 20)
opt = pe + 24
magic, = struct.unpack_from('<H', d, opt)
pe64 = magic == 0x20b
ddir = opt + (112 if pe64 else 96)
secs = [struct.unpack_from('<IIII', d, opt + optsz + i * 40 + 8) for i in range(nsec)]  # vsize, va, rawsize, rawptr
def off(rva):
    for vs, va, rs, rp in secs:
        if va <= rva < va + max(vs, rs):
            return rva - va + rp
    raise ValueError('rva %#x outside the sections' % rva)
def cstr(rva):
    o = off(rva)
    return d[o:d.index(b'\0', o)].decode('latin-1')
def thunks(rva):
    o, size = off(rva), 8 if pe64 else 4
    while True:
        v = struct.unpack_from('<Q' if pe64 else '<I', d, o)[0]
        if not v:
            return
        yield v
        o += size
out = set()
def walk(rva, delay):
    if not rva:
        return
    o = off(rva)
    while True:
        if delay:
            attr, name, hmod, iat, int_, *_ = struct.unpack_from('<IIIIIIII', d, o)
            names, step = int_ or iat, 32
        else:
            int_, ts, fwd, name, iat = struct.unpack_from('<IIIII', d, o)
            names, step = int_ or iat, 20
        if not name:
            return
        dll = cstr(name).lower()
        flag = 1 << 63 if pe64 else 1 << 31
        for t in thunks(names):
            if t & flag:
                out.add('%s!#%d' % (dll, t & 0xffff))
            else:
                out.add('%s!%s' % (dll, cstr((t & 0x7fffffff) + 2)))
        o += step
walk(struct.unpack_from('<I', d, ddir + 8)[0], False)   # import directory
walk(struct.unpack_from('<I', d, ddir + 13 * 8)[0], True)  # delay-load imports
print('\n'.join(sorted(out)))
PY
)

rc=0
case "$mode" in
list) printf '%s\n' "$imports" ;;
allow)
    [ -f "$arg" ] || { echo "no such allowlist: $arg" >&2; exit 2; }
    missing=$(comm -23 <(printf '%s\n' "$imports" | sort -u) <(grep -v '^[[:space:]]*\(#\|$\)' "$arg" | tr -d '\r' | sed 's/^\([^!]*\)!/\L\1!/' | sort -u) || true)
    n=$(printf '%s\n' "$imports" | grep -c . || true)
    if [ -n "$missing" ]; then
        echo "$EXE: imports not in $arg:"; printf '  %s\n' $missing; rc=1
    else
        echo "$EXE: all $n imports are in $(basename "$arg")"
    fi ;;
os)
    osdir="$dir/$arg"
    [ -d "$osdir" ] || { echo "no export lists in $osdir" >&2; exit 2; }
    bad=0 n=0
    for dll in $(printf '%s\n' "$imports" | cut -d'!' -f1 | sort -u); do
        list=""
        for c in "$osdir/$dll.txt" "$osdir/${dll%.dll}.txt"; do [ -f "$c" ] && list="$c" && break; done
        if [ -z "$list" ]; then # case-insensitive file name
            list=$(find "$osdir" -maxdepth 1 -iname "$dll.txt" -o -maxdepth 1 -iname "${dll%.dll}.txt" | head -1)
        fi
        funcs=$(printf '%s\n' "$imports" | grep "^$dll!" | cut -d'!' -f2-)
        if [ -z "$list" ]; then
            echo "  $dll: not a DLL of $arg (no $osdir/$dll.txt)"; bad=$((bad + $(printf '%s\n' "$funcs" | wc -l))); continue
        fi
        for f in $funcs; do
            n=$((n + 1))
            if ! tr -d '\r' <"$list" | grep -xF -- "$f" >/dev/null; then echo "  $dll!$f: missing on $arg"; bad=$((bad + 1)); fi
        done
    done
    if [ $bad -gt 0 ]; then echo "$EXE: $bad import(s) missing on $arg"; rc=1
    else echo "$EXE: all $n imports present on $arg ($(printf '%s\n' "$imports" | cut -d'!' -f1 | sort -u | tr '\n' ' '))"; fi ;;
esac

if [ $no_sse = 1 ]; then
    od="${OBJDUMP:-}"
    if [ -z "$od" ]; then
        for c in llvm-objdump i686-w64-mingw32-objdump x86_64-w64-mingw32-objdump objdump; do
            command -v "$c" >/dev/null 2>&1 && od="$c" && break
        done
    fi
    [ -n "$od" ] || { echo "--no-sse: no objdump found (set OBJDUMP)" >&2; exit 2; }
    sse=$("$od" -d "$EXE" | awk '/^[0-9a-f]+ <.*>:$/{fn=$2} /%xmm|%ymm|%mm[0-7]/{c[fn]++} END{for(k in c) print k}' | sort)
    if [ -n "$sse" ]; then
        echo "$EXE: SSE/MMX code in: $(printf '%s ' $sse | cut -c1-600)"; rc=1
    else
        echo "$EXE: no SSE/MMX instructions (x87 only)"
    fi
fi
exit $rc
