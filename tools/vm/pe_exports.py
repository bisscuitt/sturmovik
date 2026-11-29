#!/usr/bin/env python3
"""Print the export names of a PE DLL, one per line (sorted, unique).

  pe_exports.py DLL [--ordinals] [--version]

--ordinals : also list ordinal-only exports as '@<n>'
--version  : print the FileVersion from the version resource and exit
Pure python, no dependencies; safe on untrusted input (bounds-checked).
"""
import struct
import sys


class PE:
    def __init__(self, data):
        self.d = data
        if data[:2] != b"MZ":
            raise ValueError("not MZ")
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("not PE")
        nsec, = struct.unpack_from("<H", data, pe + 6)
        optsz, = struct.unpack_from("<H", data, pe + 20)
        opt = pe + 24
        magic, = struct.unpack_from("<H", data, opt)
        ddoff = opt + (96 if magic == 0x10B else 112)
        self.dirs = [struct.unpack_from("<II", data, ddoff + 8 * i) for i in range(16)]
        self.secs = []
        so = opt + optsz
        for i in range(nsec):
            name, vsz, va, rsz, raw = struct.unpack_from("<8sIIII", data, so + 40 * i)
            self.secs.append((va, max(vsz, rsz), raw, rsz))

    def off(self, rva):
        for va, sz, raw, rsz in self.secs:
            if va <= rva < va + sz:
                o = rva - va
                if o >= rsz:
                    return None
                return raw + o
        return None

    def cstr(self, rva):
        o = self.off(rva)
        if o is None:
            return None
        e = self.d.find(b"\0", o)
        return self.d[o:e].decode("latin-1")

    def exports(self, ordinals=False):
        rva, size = self.dirs[0]
        if not rva:
            return []
        o = self.off(rva)
        (_, _, _, _, _name, base, nfun, nnames, afun, anames, aords) = struct.unpack_from("<IIHHIIIIIII", self.d, o)
        names = {}
        no, oo = self.off(anames), self.off(aords)
        for i in range(nnames):
            nrva, = struct.unpack_from("<I", self.d, no + 4 * i)
            idx, = struct.unpack_from("<H", self.d, oo + 2 * i)
            names[idx] = self.cstr(nrva)
        out = set(n for n in names.values() if n)
        if ordinals:
            fo = self.off(afun)
            for i in range(nfun):
                f, = struct.unpack_from("<I", self.d, fo + 4 * i)
                if f and i not in names:
                    out.add("@%d" % (base + i))
        return sorted(out)

    def file_version(self):
        # find VS_FIXEDFILEINFO signature anywhere in the resource section
        rva, size = self.dirs[2]
        o = self.off(rva) if rva else None
        blob = self.d[o:o + size] if o is not None else self.d
        i = blob.find(struct.pack("<I", 0xFEEF04BD))
        if i < 0:
            return None
        ms, ls = struct.unpack_from("<II", blob, i + 8)
        return "%d.%d.%d.%d" % (ms >> 16, ms & 0xFFFF, ls >> 16, ls & 0xFFFF)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 1:
        print(__doc__)
        sys.exit(2)
    pe = PE(open(args[0], "rb").read())
    if "--version" in sys.argv:
        print(pe.file_version() or "unknown")
        return
    for n in pe.exports("--ordinals" in sys.argv):
        print(n)


if __name__ == "__main__":
    main()
