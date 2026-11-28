#!/usr/bin/env python3
"""Patch the manual-lookup copy protection out of the *unpacked* SU25 exe.

    python3 tools/patch_protection.py build/re/SU25_UNP.EXE build/re/SU25_NOPROT.EXE [--mode skip|any]

The check is FUN_2f5e_2574 (called once from game_main 1068:0006, before the roster):
    if (!protection_passed /*DS:282a*/) {
        load strings2.bin; r = random(0x9f);
        show phrase #(2r+2), read answer, compare (stricmp 1000:03e0) with phrase #(2r+1)
        3 wrong answers -> fatal_exit(msg 0x85)
        protection_passed = 1;
    }
    return 1;

Modes (Ghidra address -> file offset = 0x2340 + (seg-0x1000)*16 + off):
  skip (default): 2f5e:2582  74 06 (jz)  -> 90 90.  The screen is never shown; the function
                  returns 1 straight away. Nothing else reads DS:282a.
  any:            2f5e:26dc  75 0f (jnz) -> 90 90.  The screen is shown; any non-empty answer
                  is accepted on the first try.
"""
import argparse
import sys

HDR = 0x2340


def foff(seg, off):
    return HDR + (seg - 0x1000) * 16 + off


PATCHES = {
    "skip": [(0x2F5E, 0x2582, b"\x74\x06", b"\x90\x90")],
    "any": [(0x2F5E, 0x26DC, b"\x75\x0f", b"\x90\x90")],
}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("inp")
    ap.add_argument("out")
    ap.add_argument("--mode", choices=sorted(PATCHES), default="skip")
    a = ap.parse_args()
    data = bytearray(open(a.inp, "rb").read())
    if data[:2] != b"MZ" or int.from_bytes(data[8:10], "little") * 16 != HDR:
        sys.exit("not the unpacked SU25 exe (expected MZ with 0x%x-byte header); run tools/unexepack.py first" % HDR)
    for seg, off, old, new in PATCHES[a.mode]:
        p = foff(seg, off)
        cur = bytes(data[p:p + len(old)])
        if cur == new:
            print("%04x:%04x @0x%05x already patched" % (seg, off, p))
            continue
        if cur != old:
            sys.exit("%04x:%04x @0x%05x: expected %s, found %s" % (seg, off, p, old.hex(), cur.hex()))
        data[p:p + len(new)] = new
        print("%04x:%04x @0x%05x %s -> %s" % (seg, off, p, old.hex(), new.hex()))
    open(a.out, "wb").write(data)
    print("wrote", a.out)


if __name__ == "__main__":
    main()
