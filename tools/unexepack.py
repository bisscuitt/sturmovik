#!/usr/bin/env python3
"""Unpack a Microsoft EXEPACK'd MZ executable (SU25.EXE uses the 18-byte "RB" header).

Usage: unexepack.py IN.EXE OUT.EXE
"""
import struct
import sys


def unpack(data: bytes) -> bytes:
    (sig, cblp, cp, crlc, cparhdr, minalloc, maxalloc, ss, sp, csum, ip, cs) = struct.unpack_from("<2s11H", data, 0)
    assert sig == b"MZ"
    file_size = cp * 512 - ((512 - cblp) if cblp else 0)
    hdr = cparhdr * 16
    image = data[hdr:file_size]
    epk = cs * 16
    eh = image[epk:epk + 18]
    real_ip, real_cs, _mem_start, exepack_size, real_sp, real_ss, dest_len, skip_len, rb = struct.unpack_from("<8H2s", eh)
    if rb != b"RB":
        raise ValueError("not EXEPACK (no RB signature)")

    buf = bytearray(max(dest_len * 16, epk))
    buf[:epk] = image[:epk]
    src = epk - (skip_len - 1) * 16
    # skip 0xFF padding
    for _ in range(16):
        if buf[src - 1] != 0xFF:
            break
        src -= 1
    dst = dest_len * 16
    while True:
        src -= 1
        cmd = buf[src]
        src -= 2
        length = buf[src] | (buf[src + 1] << 8)
        op = cmd & 0xFE
        if op == 0xB0:
            src -= 1
            fill = buf[src]
            dst -= length
            buf[dst:dst + length] = bytes([fill]) * length
        elif op == 0xB2:
            for _ in range(length):
                src -= 1
                dst -= 1
                buf[dst] = buf[src]
        else:
            raise ValueError(f"bad exepack command {cmd:#x} at {src:#x}")
        if cmd & 1:
            break

    # relocation table follows the "Packed file is corrupt" message in the stub
    stub = image[epk:epk + exepack_size]
    msg = b"Packed file is corrupt"
    p = stub.find(msg)
    if p < 0:
        raise ValueError("cannot locate relocation table")
    p += len(msg)
    relocs = []
    for seg in range(16):
        n = struct.unpack_from("<H", stub, p)[0]
        p += 2
        for _ in range(n):
            off = struct.unpack_from("<H", stub, p)[0]
            p += 2
            relocs.append((off, seg * 0x1000))

    body = bytes(buf[:dest_len * 16])
    hdr_size = 0x1C + 4 * len(relocs)
    hdr_paras = (hdr_size + 15) // 16
    total = hdr_paras * 16 + len(body)
    out = bytearray(hdr_paras * 16)
    # memory requirements: keep the original minalloc relative to the unpacked size
    extra = max(0, (epk + exepack_size + minalloc * 16 - len(body)) // 16 + 1)
    struct.pack_into("<2s13H", out, 0, b"MZ", total % 512, (total + 511) // 512, len(relocs), hdr_paras,
                     extra, maxalloc, real_ss, real_sp, 0, real_ip, real_cs, 0x1C, 0)
    for i, (off, seg) in enumerate(relocs):
        struct.pack_into("<2H", out, 0x1C + 4 * i, off, seg)
    return bytes(out) + body


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 1
    data = open(argv[1], "rb").read()
    out = unpack(data)
    open(argv[2], "wb").write(out)
    nrel = struct.unpack_from("<H", out, 6)[0]
    print(f"unpacked {len(data)} -> {len(out)} bytes, {nrel} relocations")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
