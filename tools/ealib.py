#!/usr/bin/env python3
"""EALIB archive reader for Su-25 Stormovik (EA, 1990).

Archive layout (little endian):
    char  magic[5] = "EALIB"
    u16   count
    entry dir[count + 1]        # last entry is a terminator (empty name, offset = end of data)
      char name[13]             # NUL padded 8.3 name
      u8   method               # 0 = stored, 1 = LZSS, 3 = stored (PXPK pictures, own compression)
      u32  offset               # absolute file offset
Method 1 payload: u32 unpacked_size, then Okumura LZSS (N=4096, F=18, THRESHOLD=2,
ring buffer pre-filled with spaces, r starts at N-F).

Usage: ealib.py list   SU25.0 ...
       ealib.py extract OUTDIR SU25.0 ...
"""
import os
import struct
import sys


def lzss_decode(src: bytes, outlen: int) -> bytes:
    N, F, TH = 4096, 18, 2
    ring = bytearray(b" " * N)
    r = N - F
    out = bytearray()
    i = 0
    flags = 0
    n = len(src)
    while len(out) < outlen and i < n:
        flags >>= 1
        if not flags & 0x100:
            flags = src[i] | 0xFF00
            i += 1
        if flags & 1:
            if i >= n:
                break
            c = src[i]
            i += 1
            out.append(c)
            ring[r] = c
            r = (r + 1) & (N - 1)
        else:
            if i + 1 >= n:
                break
            a, b = src[i], src[i + 1]
            i += 2
            pos = a | ((b & 0xF0) << 4)
            ln = (b & 0x0F) + TH + 1
            for k in range(ln):
                c = ring[(pos + k) & (N - 1)]
                out.append(c)
                ring[r] = c
                r = (r + 1) & (N - 1)
    return bytes(out[:outlen])


class Entry:
    __slots__ = ("name", "method", "offset", "size", "archive")

    def __init__(self, name, method, offset, size, archive):
        self.name, self.method, self.offset, self.size, self.archive = name, method, offset, size, archive


def read_dir(path):
    d = open(path, "rb").read()
    if d[:5] != b"EALIB":
        raise ValueError(f"{path}: not an EALIB archive")
    count = struct.unpack_from("<H", d, 5)[0]
    raw = []
    for k in range(count + 1):
        o = 7 + k * 18
        name = d[o:o + 13].split(b"\0")[0].decode("latin1")
        raw.append((name, d[o + 13], struct.unpack_from("<I", d, o + 14)[0]))
    ents = [Entry(n, m, off, raw[k + 1][2] - off, path) for k, (n, m, off) in enumerate(raw[:-1])]
    return d, ents


def load(data: bytes, e: Entry) -> bytes:
    raw = data[e.offset:e.offset + e.size]
    if e.method == 1:
        ul = struct.unpack_from("<I", raw, 0)[0]
        out = lzss_decode(raw[4:], ul)
        if len(out) != ul:
            raise ValueError(f"{e.name}: short decode {len(out)}/{ul}")
        return out
    return raw


class GameData:
    """Case-insensitive view over all SU25.* archives in a directory."""

    def __init__(self, gamedir):
        self.files = {}
        for fn in sorted(os.listdir(gamedir)):
            up = fn.upper()
            if up.startswith("SU25.") and up[5:].isdigit():
                d, ents = read_dir(os.path.join(gamedir, fn))
                for e in ents:
                    self.files.setdefault(e.name.upper(), (d, e))

    def names(self):
        return sorted(self.files)

    def get(self, name) -> bytes:
        d, e = self.files[name.upper()]
        return load(d, e)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 1
    cmd = argv[1]
    if cmd == "list":
        for p in argv[2:]:
            _, ents = read_dir(p)
            print(f"== {p} ({len(ents)} entries)")
            for e in ents:
                print(f"  {e.name:14s} m={e.method} off={e.offset:#07x} csize={e.size}")
    elif cmd == "extract":
        out = argv[2]
        os.makedirs(out, exist_ok=True)
        n = 0
        for p in argv[3:]:
            d, ents = read_dir(p)
            for e in ents:
                open(os.path.join(out, e.name), "wb").write(load(d, e))
                n += 1
        print(f"extracted {n} files to {out}")
    else:
        print(__doc__)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
